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
/** A reply is due within the DSP's codec time plus two frames on the
 *  link (about 4 ms); this leaves room for its main loop. */
#define REPLY_MS 60
#define SELFTEST_MS 5000

/* The exchange in progress, filled by the receive interrupt */
static volatile uint8_t wantOp;   /* reply opcode, 0 none */
static volatile uint8_t wantLeft; /* replies still due */
static uint8_t *volatile outBuf;  /* OP_VOC_STATUS, BITS, SELFTEST payload */
static volatile uint8_t outSize, outLen;
static int16_t *volatile pcmOut;  /* OP_VOC_PCM halves */
static volatile uint8_t nakOp, nakReason;
static volatile bool naked;

static void putLe16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

void dspVoc_rxIsr(uint8_t op, const uint8_t *p, uint8_t n)
{
    if ((op != wantOp) || (wantLeft == 0))
        return;

    if (op == OP_VOC_PCM) {
        /* [seq][half][info][80 x s16 le] */
        int16_t *pcm = pcmOut;
        if ((n != 3 + 2 * HALF) || (pcm == NULL) || (p[1] > 1))
            return;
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

void dspVoc_nakIsr(uint8_t op, uint8_t reason)
{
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

static void expect(uint8_t op, uint8_t count, uint8_t *buf, uint8_t size,
                   int16_t *pcm)
{
    __asm volatile("clrpsw i" ::: "memory");
    wantOp = op;
    wantLeft = count;
    outBuf = buf;
    outSize = size;
    outLen = 0;
    pcmOut = pcm;
    naked = false;
    __asm volatile("setpsw i" ::: "memory");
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
    if (ret == 0)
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
                    (vst != NULL) ? vst : scratch, VST_LEN, NULL, REPLY_MS);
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
        if (!dspHost_vocSend(f, frameBuild(f, OP_VOC_ENC, p, sizeof(p))))
            ret = -EIO;
    }
    if (ret == 0)
        ret = await(OP_VOC_ENC, REPLY_MS);
    wantOp = 0;
    dspHost_vocUnlock();
    seq++;

    /* [seq][n][n bytes][r] */
    if ((ret == 0)
        && ((outLen < 2) || (bits[1] > AMBE_BYTES) || (outLen < 2 + bits[1])))
        ret = -EIO;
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

int dspVoc_selftest(uint8_t frames, uint8_t *buf, uint8_t size)
{
    int ret = exchange(OP_VOC_SELFTEST, &frames, frames ? 1 : 0,
                       OP_VOC_SELFTEST_REPLY, 1, buf, size, NULL, SELFTEST_MS);
    return (ret == 0) ? outLen : ret;
}

/* ---- the vocoder_ops provider --------------------------------------- */

static int ambeInit(void)
{
    uint8_t vst[VST_LEN];

    int ret = dspVoc_status(vst);
    if (ret < 0)
        return ret;
    if (vst[VST_OVERLAY] != VOC_OVL_READY)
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

const struct vocoder_ops dsp_vocoder_imbe = {
    .name = "IMBE (DSP)",
    .init = imbeInit,
    .terminate = ambeTerminate,
    .encode = imbeEncode,
    .decode = imbeDecode,
    .frameBytes = IMBE_BYTES,
    .pcmSamples = FRAME_SAMPLES,
    .reset = imbeReset,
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
};
