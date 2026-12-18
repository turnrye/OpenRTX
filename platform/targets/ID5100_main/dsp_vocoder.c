/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Voice codecs on the DSP, over the link (dsp_vocoder.h). One exchange at
 * a time: the caller holds the link, sends its frames and clocks the
 * replies in; the receive interrupt drops each reply where the exchange
 * asked for it.
 */
#include <errno.h>
#include <string.h>
#include "dsp_host.h"
#include "dsp_proto.h"
#include "dsp_vocoder.h"
#include "interfaces/delays.h"

#define HALF 80
#define FRAME_SAMPLES 160
#define AMBE_BYTES 9
#define AMBE_RAW_BYTES 6
#define IMBE_BYTES 11
#define C2_BYTES 8
/** A reply is due within the DSP's codec time plus two frames on the
 *  link (about 4 ms); this leaves room for its main loop. */
#define REPLY_MS 60
/** A CFG may load an overlay first: Codec 2's (codec 4, 36 KB) or, after
 *  it, Icom's again (codec 1, 57 KB), about 0.1 s each from the DSP's flash */
#define CFG_MS 500
#define SELFTEST_MS 5000
/** A 64 KB erase takes the EN25Q40 up to 2 s; the DSP waits up to 3 */
#define FLASH_MS 4000

/* The exchange in progress, filled by the receive interrupt */
static volatile uint8_t wantOp;   /* reply opcode, 0 none */
static volatile uint8_t wantLeft; /* replies still due */
static uint8_t *volatile outBuf;  /* OP_VOC_STATUS, BITS, SELFTEST payload */
static volatile uint8_t outSize, outLen;
static int16_t *volatile pcmOut;  /* OP_VOC_PCM halves */
static volatile uint8_t nakOp, nakReason;
static volatile bool naked;

/* Frames the DSP sent by itself (the mic route), for dspVoc_micFrame() */
#define MIC_FRAMES 8
static uint8_t micBuf[MIC_FRAMES][IMBE_BYTES];
static uint8_t micLen[MIC_FRAMES];
static volatile uint8_t micHead, micTail; /* ISR writes head, thread tail */

/* Counters for the console (dspVoc_diag) */
static struct dspVocDiag diag;

/* The last vocoder frames on the link, both ways (dspVoc_trace()) */
#define TRACE_LEN 32
static struct dspVocTrace trace[TRACE_LEN];
static volatile uint16_t traceNext;

static void traceAdd(uint8_t dir, uint8_t op, uint8_t n, const uint8_t *p)
{
    const uint16_t i = (uint16_t)(traceNext % TRACE_LEN);
    trace[i].ms = (uint32_t)getTick();
    trace[i].dir = dir;
    trace[i].op = op;
    trace[i].len = n;
    trace[i].b0 = ((p != NULL) && (n > 0)) ? p[0] : 0;
    trace[i].b1 = ((p != NULL) && (n > 1)) ? p[1] : 0;
    traceNext = (uint16_t)(traceNext + 1u);
}

size_t dspVoc_trace(struct dspVocTrace *out, size_t max)
{
    const uint16_t end = traceNext;
    size_t n = (end < TRACE_LEN) ? end : TRACE_LEN;
    if (n > max)
        n = max;
    for (size_t k = 0; k < n; k++)
        out[k] = trace[(uint16_t)(end - n + k) % TRACE_LEN];
    return n;
}

static void putLe16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

void dspVoc_rxIsr(uint8_t op, const uint8_t *p, uint8_t n)
{
    traceAdd(DSPVOC_TRACE_RX, op, n, p);
    diag.replies++;
    diag.lastOp = op;
    diag.lastLen = n;
    if ((op != wantOp) || (wantLeft == 0)) {
        /* Frames the DSP encodes from the mic by itself (VOC_CF_MIC on
         * id5100-dsp's vocoder-voice): [seq][n][n bytes][r] */
        if ((op == OP_VOC_BITS) && (n >= 2) && (p[1] <= IMBE_BYTES)
            && (n >= 2 + p[1])) {
            uint8_t h = micHead;
            if ((uint8_t)(h - micTail) < MIC_FRAMES) {
                micLen[h % MIC_FRAMES] = p[1];
                memcpy(micBuf[h % MIC_FRAMES], &p[2], p[1]);
                micHead = (uint8_t)(h + 1);
            } else {
                diag.micDrops++;
            }
            return;
        }
        diag.unexpected++;
        return;
    }

    if (op == OP_VOC_PCM) {
        /* [seq][half][info][80 x s16 le] */
        int16_t *pcm = pcmOut;
        if ((n != 3 + 2 * HALF) || (pcm == NULL) || (p[1] > 1)) {
            diag.badReplies++;
            return;
        }
        for (unsigned i = 0; i < HALF; i++)
            pcm[p[1] * HALF + i] = (int16_t)(p[3 + 2 * i]
                                             | (p[4 + 2 * i] << 8));
    } else {
        uint8_t k = (n < outSize) ? n : outSize;
        if (outBuf != NULL)
            memcpy(outBuf, p, k);
        outLen = k;
    }
    wantLeft--;
}

int dspVoc_micFrame(uint8_t *frame, uint8_t *len)
{
    const uint8_t t = micTail;
    if (t == micHead)
        return -EAGAIN;
    *len = micLen[t % MIC_FRAMES];
    memcpy(frame, micBuf[t % MIC_FRAMES], *len);
    micTail = (uint8_t)(t + 1);
    return 0;
}

void dspVoc_nakIsr(uint8_t op, uint8_t reason)
{
    traceAdd(DSPVOC_TRACE_NAK, op, 1, &reason);
    diag.naks++;
    nakOp = op;
    nakReason = reason;
    naked = true;
}

/**
 * Frame a command: [LEN][OP][payload][FF].
 *
 * @return its length.
 */
static uint8_t frameBuild(uint8_t *f, uint8_t op, const uint8_t *p, uint8_t n)
{
    f[0] = (uint8_t)(n + 2);
    f[1] = op;
    if (n)
        memcpy(&f[2], p, n);
    f[2 + n] = 0xFF;
    return (uint8_t)(n + 3);
}

/* The exchange is set up with the receive interrupt off (the RX610's I
 * flag); the host test has no interrupt. */
#ifdef __RX__
#define IRQ_OFF() __asm volatile("clrpsw i" ::: "memory")
#define IRQ_ON() __asm volatile("setpsw i" ::: "memory")
#else
#define IRQ_OFF()
#define IRQ_ON()
#endif

void dspVoc_diag(struct dspVocDiag *out)
{
    *out = diag;
}

static void expect(uint8_t op, uint8_t count, uint8_t *buf, uint8_t size,
                   int16_t *pcm)
{
    IRQ_OFF();
    wantOp = op;
    wantLeft = count;
    outBuf = buf;
    outSize = size;
    outLen = 0;
    pcmOut = pcm;
    naked = false;
    IRQ_ON();
}

/**
 * Wait for the replies expect() asked for, clocking them in.
 *
 * @param cmd: the command they answer, for its NAK.
 * @param ms: how long.
 * @return 0, -EINVAL on a NAK, -ETIMEDOUT.
 */
static int await(uint8_t cmd, uint16_t ms)
{
    long long end = getTick() + ms;
    int ret = 0;

    while (wantLeft != 0) {
        if (naked && (nakOp == cmd)) {
            ret = (nakReason == NAK_UNKNOWN_OP) ? -ENOTSUP : -EINVAL;
            break;
        }
        if (getTick() >= end) {
            diag.timeouts++;
            ret = -ETIMEDOUT;
            break;
        }
        dspHost_vocPump();
        sleepFor(0, 1);
    }
    wantOp = 0;
    return ret;
}

/**
 * One command and its replies, holding the link.
 */
static int exchange(uint8_t cmd, const uint8_t *p, uint8_t n, uint8_t replyOp,
                    uint8_t count, uint8_t *buf, uint8_t size, int16_t *pcm,
                    uint16_t ms)
{
    uint8_t f[8 + 2 * HALF];

    if (!dspHost_ortxReady())
        return -ENODEV;
    dspHost_vocLock();
    expect(replyOp, count, buf, size, pcm);
    int ret = dspHost_vocSend(f, frameBuild(f, cmd, p, n)) ? 0 : -EIO;
    traceAdd((ret == 0) ? DSPVOC_TRACE_TX : DSPVOC_TRACE_TX_FAIL, cmd, n, p);
    if (ret != 0)
        diag.sendFails++;
    else
        ret = await(cmd, ms);
    wantOp = 0;
    dspHost_vocUnlock();
    return ret;
}

int dspVoc_status(uint8_t *vst)
{
    int ret = exchange(OP_VOC_STATUS_REQ, NULL, 0, OP_VOC_STATUS, 1, vst,
                       VST_LEN, NULL, REPLY_MS);
    return (ret == 0) ? outLen : ret;
}

int dspVoc_config(uint8_t codec, uint8_t flags, uint8_t *vst)
{
    static uint8_t scratch[VST_LEN];
    const uint8_t p[2] = { codec, flags };

    return exchange(OP_VOC_CFG, p, sizeof(p), OP_VOC_STATUS, 1,
                    (vst != NULL) ? vst : scratch, VST_LEN, NULL, CFG_MS);
}

int dspVoc_encode(const int16_t *pcm, uint8_t *frame, uint8_t *len)
{
    static uint8_t seq;
    uint8_t f[5 + 2 * HALF];
    uint8_t bits[3 + IMBE_BYTES];

    if (!dspHost_ortxReady())
        return -ENODEV;

    dspHost_vocLock();
    expect(OP_VOC_BITS, 1, bits, sizeof(bits), NULL);
    int ret = 0;
    for (uint8_t half = 0; (half < 2) && (ret == 0); half++) {
        uint8_t p[2 + 2 * HALF];
        p[0] = seq;
        p[1] = half;
        for (unsigned i = 0; i < HALF; i++)
            putLe16(&p[2 + 2 * i], (uint16_t)pcm[half * HALF + i]);
        if (!dspHost_vocSend(f, frameBuild(f, OP_VOC_ENC, p, sizeof(p)))) {
            diag.sendFails++;
            ret = -EIO;
        }
    }
    if (ret == 0)
        ret = await(OP_VOC_ENC, REPLY_MS);
    wantOp = 0;
    dspHost_vocUnlock();
    seq++;

    /* [seq][n][n bytes][r] */
    if ((ret == 0)
        && ((outLen < 2) || (bits[1] > IMBE_BYTES) || (outLen < 2 + bits[1]))) {
        diag.badReplies++;
        ret = -EIO;
    }
    if (ret == 0) {
        memcpy(frame, &bits[2], bits[1]);
        *len = bits[1];
    }
    return ret;
}

int dspVoc_decode(const uint8_t *frame, uint8_t len, int16_t *pcm)
{
    static uint8_t seq;
    uint8_t p[1 + IMBE_BYTES];

    if ((len == 0) || (len > IMBE_BYTES))
        return -EINVAL;
    p[0] = seq++;
    memcpy(&p[1], frame, len);
    return exchange(OP_VOC_DEC, p, (uint8_t)(1 + len), OP_VOC_PCM, 2, NULL, 0,
                    pcm, REPLY_MS);
}

enum dspVocC2 dspVoc_codec2(uint8_t *state, uint32_t *crc)
{
    uint8_t vst[VST_LEN];

    *state = 0;
    *crc = 0;
    int ret = dspVoc_status(vst);
    if (ret == -ENOTSUP)
        return DSPVOC_C2_NOCODEC;
    if (ret < 0)
        return DSPVOC_C2_NOFW;
    if (ret < VST_LEN)
        return DSPVOC_C2_NOCODEC; /* a firmware before codec 4 */
    *state = vst[VST_C2];
    *crc = (uint32_t)vst[VST_C2_CRC] | ((uint32_t)vst[VST_C2_CRC + 1] << 8)
         | ((uint32_t)vst[VST_C2_CRC + 2] << 16)
         | ((uint32_t)vst[VST_C2_CRC + 3] << 24);
    switch (vst[VST_C2]) {
        case VOC_C2_READY:
        case VOC_C2_IDLE:
            return DSPVOC_C2_OK;
        case VOC_C2_WAIT:
            return DSPVOC_C2_WAIT;
        case VOC_C2_NONE:
            return DSPVOC_C2_MISSING;
        default:
            return DSPVOC_C2_STALE;
    }
}

int dspVoc_selftest(uint8_t frames, uint8_t *buf, uint8_t size)
{
    int ret = exchange(OP_VOC_SELFTEST, &frames, frames ? 1 : 0,
                       OP_VOC_SELFTEST_REPLY, 1, buf, size, NULL, SELFTEST_MS);
    return (ret == 0) ? outLen : ret;
}

int dspVoc_selftest2(uint8_t frames, uint8_t codec, uint8_t *buf, uint8_t size)
{
    const uint8_t p[2] = { frames, codec };
    int ret = exchange(OP_VOC_SELFTEST, p, sizeof(p), OP_VOC_SELFTEST2, 1, buf,
                       size, NULL, SELFTEST_MS);
    return (ret == 0) ? outLen : ret;
}

int dspVoc_flash(uint8_t cmd, uint32_t addr, const uint8_t *data, uint8_t n,
                 uint32_t len, uint8_t *result, uint8_t *sr, uint32_t *crc)
{
    uint8_t p[4 + 128];
    uint8_t r[10];
    uint8_t k = 4;

    if (n > 128)
        return -EINVAL;
    p[0] = cmd;
    p[1] = (uint8_t)(addr & 0xFF);
    p[2] = (uint8_t)((addr >> 8) & 0xFF);
    p[3] = (uint8_t)((addr >> 16) & 0xFF);
    if (cmd == VFL_WRITE) {
        memcpy(&p[4], data, n);
        k = (uint8_t)(4 + n);
    } else if (cmd == VFL_CRC) {
        p[4] = (uint8_t)(len & 0xFF);
        p[5] = (uint8_t)((len >> 8) & 0xFF);
        p[6] = (uint8_t)((len >> 16) & 0xFF);
        k = 7;
    }
    int ret = exchange(OP_VOC_FLASH, p, k, OP_VOC_FLASH_REPLY, 1, r, sizeof(r),
                       NULL, FLASH_MS);
    if ((ret == 0) && (outLen < sizeof(r)))
        ret = -EIO;
    if (ret == 0) {
        *result = r[4];
        *sr = r[5];
        *crc = (uint32_t)r[6] | ((uint32_t)r[7] << 8) | ((uint32_t)r[8] << 16)
             | ((uint32_t)r[9] << 24);
    }
    return ret;
}

int dspVoc_load(uint8_t *vst)
{
    return exchange(OP_VOC_LOAD, NULL, 0, OP_VOC_STATUS, 1, vst, VST_LEN, NULL,
                    FLASH_MS);
}

/* ---- the vocoder_ops provider --------------------------------------- */

/* Protocol 0.7 routes the codec's audio on the DSP: decoded speech to the
 * speaker player (VOC_CF_SPEAKER), the mic into the encoder (VOC_CF_MIC) */
#define ROUTE_PROTO_MINOR 7u

static uint8_t routeCodec; /* VOC_CODEC_* routed, VOC_CODEC_OFF none */
static volatile uint8_t routeFlags;
static uint8_t routeBytes;
static uint8_t routeSeq;

static int routeStart(uint8_t codec, uint8_t bytes, bool encode)
{
    uint8_t vst[VST_LEN];

    if (dspHost_ortxMinor() < ROUTE_PROTO_MINOR) {
        diag.routeFails++;
        diag.routeErr = -ENOTSUP;
        return -ENOTSUP; /* the MAIN carries the samples, as before */
    }

    const uint8_t band = dspHost_rxBand();
    uint8_t flags = VOC_CF_MIC;
    if (!encode)
        flags = (uint8_t)(VOC_CF_SPEAKER | (band ? VOC_CF_CHAN_B : 0u));

    micTail = micHead; /* no frame of an earlier take */
    int ret = dspVoc_config(codec, flags, vst);
    if ((ret == 0) && ((vst[VST_FLAGS] & flags) != flags))
        ret = -ENOTSUP;
    if (ret < 0) {
        diag.routeFails++;
        diag.routeErr = (int16_t)ret;
        (void)dspVoc_config(codec, 0, NULL);
        return (ret == -ENOTSUP) ? ret : -EIO;
    }

    diag.routes++;
    diag.routeFlags = flags;
    routeCodec = codec;
    routeFlags = flags;
    routeBytes = bytes;
    routeSeq = 0;
    if (!encode)
        dspHost_vocSpeaker(true, band);
    return 0;
}

void dspVoc_testRoute(bool on, uint8_t band)
{
    /* The route's state as routeStart() leaves it for the codec 4 (or any)
     * route playing, without a DSP to configure: for the speaker's gate */
    routeFlags = on ? (uint8_t)(VOC_CF_SPEAKER | (band ? VOC_CF_CHAN_B : 0u)) :
                      0u;
    diag.routeFlags = routeFlags;
}

int dspVoc_routedSpeaker(void)
{
    const uint8_t f = routeFlags;
    if ((f & VOC_CF_SPEAKER) == 0)
        return -1;
    return (f & VOC_CF_CHAN_B) ? 1 : 0;
}

static int routePlay(const uint8_t *frame, uint8_t gainPercent)
{
    uint8_t p[1 + IMBE_BYTES];

    /* The DSP has no gain: a faded frame still keeps its decoder in step */
    (void)gainPercent;
    if ((routeFlags & VOC_CF_SPEAKER) == 0)
        return -EPERM;
    p[0] = routeSeq++;
    memcpy(&p[1], frame, routeBytes);
    const int ret = exchange(OP_VOC_DEC, p, (uint8_t)(1 + routeBytes), 0, 0,
                             NULL, 0, NULL, 0);
    diag.played++;
    if (ret < 0)
        diag.playFails++;
    return ret;
}

static int routeRecord(uint8_t *frame)
{
    uint8_t buf[IMBE_BYTES];
    uint8_t len;

    if ((routeFlags & VOC_CF_MIC) == 0)
        return -EPERM;
    int ret = dspVoc_micFrame(buf, &len);
    while ((ret == 0) && (len != routeBytes)) {
        diag.badReplies++;
        ret = dspVoc_micFrame(buf, &len);
    }
    if (ret == 0) {
        memcpy(frame, buf, routeBytes);
        diag.recorded++;
    }
    return ret;
}

static void routeStop(void)
{
    if (routeFlags & VOC_CF_SPEAKER)
        dspHost_vocSpeaker(false, 0);
    routeFlags = 0;
    diag.routeFlags = 0;
    (void)dspVoc_config(routeCodec, 0, NULL);
}

static int ambeInit(void)
{
    uint8_t vst[VST_LEN];

    int ret = dspVoc_status(vst);
    if (ret < 0)
        return ret;
    /* OUT: Codec 2 holds its RAM; the CFG reads it back (codec 4 DSPs) */
    if ((vst[VST_OVERLAY] != VOC_OVL_READY)
        && (vst[VST_OVERLAY] != VOC_OVL_OUT))
        return -ENOENT;
    return dspVoc_config(VOC_CODEC_AMBE, 0, NULL);
}

static void ambeTerminate(void)
{
    (void)dspVoc_config(VOC_CODEC_OFF, 0, NULL);
}

static int ambeEncode(const int16_t *pcm, uint8_t *frame)
{
    uint8_t len;
    int ret = dspVoc_encode(pcm, frame, &len);

    return ((ret == 0) && (len != AMBE_BYTES)) ? -EIO : ret;
}

static int ambeDecode(const uint8_t *frame, int16_t *pcm)
{
    return dspVoc_decode(frame, AMBE_BYTES, pcm);
}

static void ambeReset(void)
{
    /* CFG resets both directions; the codec thread runs one at a time */
    (void)dspVoc_config(VOC_CODEC_AMBE, 0, NULL);
}

/* IMBE: no overlay needed */

static int imbeInit(void)
{
    return dspVoc_config(VOC_CODEC_IMBE, 0, NULL);
}

static int imbeEncode(const int16_t *pcm, uint8_t *frame)
{
    uint8_t len;
    int ret = dspVoc_encode(pcm, frame, &len);

    return ((ret == 0) && (len != IMBE_BYTES)) ? -EIO : ret;
}

static int imbeDecode(const uint8_t *frame, int16_t *pcm)
{
    return dspVoc_decode(frame, IMBE_BYTES, pcm);
}

static void imbeReset(void)
{
    (void)dspVoc_config(VOC_CODEC_IMBE, 0, NULL);
}

/* AMBE+2 (DMR): no overlay; a DSP firmware without it answers NAK 3 */

static int ambe2Init(void)
{
    uint8_t vst[VST_LEN];

    int ret = dspVoc_config(VOC_CODEC_AMBE2, 0, vst);
    if ((ret == 0) && (vst[VST_CODEC] != VOC_CODEC_AMBE2))
        ret = -ENOTSUP;
    return ret;
}

static void ambe2Reset(void)
{
    (void)dspVoc_config(VOC_CODEC_AMBE2, 0, NULL);
}

static int ambe2RouteStart(pathId path, bool encode)
{
    (void)path;
    return routeStart(VOC_CODEC_AMBE2, AMBE_BYTES, encode);
}

static int imbeRouteStart(pathId path, bool encode)
{
    (void)path;
    return routeStart(VOC_CODEC_IMBE, IMBE_BYTES, encode);
}

static int ambeRouteStart(pathId path, bool encode)
{
    (void)path;
    return routeStart(VOC_CODEC_AMBE, AMBE_BYTES, encode);
}

/* Codec 2 (codec 4): its overlay must be in the DSP's flash and current */

static int c2Init(void)
{
    uint8_t state;
    uint32_t crc;

    switch (dspVoc_codec2(&state, &crc)) {
        case DSPVOC_C2_OK:
            break;
        case DSPVOC_C2_NOFW:
            return -ENODEV;
        case DSPVOC_C2_NOCODEC:
            return -ENOTSUP;
        case DSPVOC_C2_WAIT:
            return -EAGAIN;
        default:
            return -ENOENT; /* missing or stale: flash the kit's blob */
    }
    int ret = dspVoc_config(VOC_CODEC_C2, 0, NULL);
    /* A NAK: it could not load (a bad CRC while loading, say) */
    return (ret == -EINVAL) ? -ENOENT : ret;
}

static int c2Encode(const int16_t *pcm, uint8_t *frame)
{
    uint8_t len;
    int ret = dspVoc_encode(pcm, frame, &len);

    return ((ret == 0) && (len != C2_BYTES)) ? -EIO : ret;
}

static int c2Decode(const uint8_t *frame, int16_t *pcm)
{
    return dspVoc_decode(frame, C2_BYTES, pcm);
}

static void c2Reset(void)
{
    (void)dspVoc_config(VOC_CODEC_C2, 0, NULL);
}

static int c2RouteStart(pathId path, bool encode)
{
    (void)path;
    return routeStart(VOC_CODEC_C2, C2_BYTES, encode);
}

const struct vocoder_ops dsp_vocoder_codec2 = {
    .name = "Codec 2 (DSP)",
    .init = c2Init,
    .terminate = ambeTerminate,
    .encode = c2Encode,
    .decode = c2Decode,
    .frameBytes = C2_BYTES,
    .pcmSamples = FRAME_SAMPLES,
    .reset = c2Reset,
    .routeStart = c2RouteStart,
    .routePlay = routePlay,
    .routeRecord = routeRecord,
    .routeStop = routeStop,
};

const struct vocoder_ops dsp_vocoder_imbe = {
    .name = "IMBE (DSP)",
    .init = imbeInit,
    .terminate = ambeTerminate,
    .encode = imbeEncode,
    .decode = imbeDecode,
    .frameBytes = IMBE_BYTES,
    .pcmSamples = FRAME_SAMPLES,
    .reset = imbeReset,
    .routeStart = imbeRouteStart,
    .routePlay = routePlay,
    .routeRecord = routeRecord,
    .routeStop = routeStop,
};

const struct vocoder_ops dsp_vocoder_ambe = {
    .name = "AMBE (DSP)",
    .init = ambeInit,
    .terminate = ambeTerminate,
    .encode = ambeEncode,
    .decode = ambeDecode,
    .frameBytes = AMBE_BYTES,
    .pcmSamples = FRAME_SAMPLES,
    .reset = ambeReset,
    .routeStart = ambeRouteStart,
    .routePlay = routePlay,
    .routeRecord = routeRecord,
    .routeStop = routeStop,
};

const struct vocoder_ops dsp_vocoder_ambe2 = {
    .name = "AMBE+2 (DSP)",
    .init = ambe2Init,
    .terminate = ambeTerminate,
    .encode = ambeEncode,
    .decode = ambeDecode,
    .frameBytes = AMBE_BYTES,
    .pcmSamples = FRAME_SAMPLES,
    .reset = ambe2Reset,
    .routeStart = ambe2RouteStart,
    .routePlay = routePlay,
    .routeRecord = routeRecord,
    .routeStop = routeStop,
};
