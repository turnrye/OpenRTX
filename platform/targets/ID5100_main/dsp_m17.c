/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <errno.h>
#include <string.h>
#include "dsp_m17.h"
#include "dsp_proto.h"

/* The DSP's symbols are the modem interface's, value for value */
#if (RX_M17_SYMBOLS != M17_MODEM_SYMBOLS) \
    || (RX_SOFT_OUTER != M17_MODEM_SOFT_OUTER)
#error "The DSP M17 symbols do not match interfaces/m17modem.h"
#endif

/* Longest symbol count, as the 0xFF terminator ends LEN's range */
#define TX_MAX_SYMBOLS 255

int dspM17_parseRx(const uint8_t *payload, size_t len,
                   struct m17ModemFrame *frame, uint8_t *band, uint8_t *seq)
{
    static const uint8_t syncOf[] = {
        [RXK_NONE] = M17_MODEM_SYNC_NONE,
        [RXK_LSF] = M17_MODEM_SYNC_LSF,
        [RXK_STREAM] = M17_MODEM_SYNC_STREAM,
        [RXK_PACKET] = M17_MODEM_SYNC_PACKET,
        [RXK_BERT] = M17_MODEM_SYNC_BERT,
        [RXK_EOT] = M17_MODEM_SYNC_EOT,
        [RXK_LOST] = M17_MODEM_SYNC_LOST,
    };

    if (len < RXS_SYMBOLS)
        return -EINVAL;

    const uint8_t kind = payload[RXS_KIND] & RXK_MASK;
    if (kind >= sizeof(syncOf))
        return -EINVAL;

    const bool ends = (kind == RXK_EOT) || (kind == RXK_LOST);
    const size_t nsym = ends ? 0 : RX_M17_SYMBOLS;
    if (len != RXS_SYMBOLS + nsym)
        return -EINVAL;

    /* With a missed syncword, the DSP's guess between stream and packet */
    const uint8_t guess = (payload[RXS_KIND] & RXK_GUESS_MASK)
                       >> RXK_GUESS_SHIFT;

    *band = payload[RXS_BAND];
    *seq = payload[RXS_SEQ];
    frame->sync = syncOf[kind];
    frame->guess = M17_MODEM_SYNC_NONE;
    if ((kind == RXK_NONE) && ((guess == RXK_STREAM) || (guess == RXK_PACKET)))
        frame->guess = syncOf[guess];
    frame->newLock = (payload[RXS_KIND] & RXK_NEW_LOCK) != 0;
    frame->quality = payload[RXS_QUALITY];
    frame->nsym = (uint8_t)nsym;
    memcpy(frame->symbols, &payload[RXS_SYMBOLS], nsym);

    return 0;
}

/** A little-endian 16-bit field. */
static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

/** A little-endian 32-bit field. */
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)le16(p) | ((uint32_t)le16(p + 2) << 16);
}

/*
 * A 0.7 status section as it came: its bytes after the header, and where
 * dsp_proto.h's layout puts its header. The ST_* offsets of its fields
 * count from there, so a field is read at the same distance from the header
 * wherever the section sits, and reads zero past the section's length.
 */
struct section {
    const uint8_t *body;
    size_t len;
    size_t base;
};

static const uint8_t *field(const struct section *s, size_t off, size_t size)
{
    static const uint8_t zero[4] = { 0 };
    const size_t at = off - s->base - ST_SEC_HDR;
    return ((at + size) <= s->len) ? &s->body[at] : zero;
}

static uint8_t u8(const struct section *s, size_t off)
{
    return *field(s, off, 1);
}

static uint16_t s16(const struct section *s, size_t off)
{
    return le16(field(s, off, 2));
}

static uint32_t s32(const struct section *s, size_t off)
{
    return le32(field(s, off, 4));
}

static void parsePhy(const struct section *s, struct dspStatusPhy *phy)
{
    for (size_t b = 0; b < 2; b++) {
        phy->mode[b] = u8(s, ST_PHY_MODE + b);
        phy->heard[b] = u8(s, ST_PHY_HEARD + b);
        phy->kind[b] = u8(s, ST_PHY_KIND + b);
        phy->locks[b] = s16(s, ST_PHY_LOCKS + 2 * b);
        phy->detects[b] = s16(s, ST_PHY_DETECTS + 2 * b);
    }
    phy->pol = u8(s, ST_PHY_POL);
    phy->polFound = u8(s, ST_PHY_POL_FOUND);
    phy->drops = s16(s, ST_PHY_DROPS);
    phy->txMode = u8(s, ST_PHY_TX_MODE);
    phy->flips = u8(s, ST_PHY_FLIPS);
}

static void parseVoc(const struct section *s, struct dspStatusVoc *voc)
{
    voc->overlay = u8(s, ST_VOC_OVERLAY);
    voc->codec = u8(s, ST_VOC_CODEC);
    voc->flags = u8(s, ST_VOC_FLAGS);
    voc->chan = u8(s, ST_VOC_CHAN);
    voc->encoded = s32(s, ST_VOC_ENCODED);
    voc->decoded = s32(s, ST_VOC_DECODED);
    voc->encMax = s32(s, ST_VOC_ENC_MAX);
    voc->decMax = s32(s, ST_VOC_DEC_MAX);
    voc->txFrames = s16(s, ST_VOC_TX_FRAMES);
    voc->txDrops = s16(s, ST_VOC_TX_DROPS);
    voc->slow = u8(s, ST_VOC_SLOW);
    voc->spkDrops = u8(s, ST_VOC_SPK_DROPS);
}

static void parseFsk(const struct section *s, struct dspStatusFsk *fsk)
{
    fsk->state = u8(s, ST_FSK_STATE);
    fsk->reason = u8(s, ST_FSK_REASON);
    fsk->played = s32(s, ST_FSK_PLAYED);
    fsk->loaded = s16(s, ST_FSK_LOADED);
    fsk->underruns = s16(s, ST_FSK_UNDERRUNS);
    fsk->rxDrops = s16(s, ST_FSK_RX_DROPS);
}

static void parseSpk(const struct section *s, struct dspStatusSpk *spk)
{
    spk->ms = s32(s, ST_SPK_MS);
    spk->peak = s16(s, ST_SPK_PEAK);
    spk->windows = s16(s, ST_SPK_WINDOWS);
    spk->voc = s32(s, ST_SPK_VOC);
    spk->main = s32(s, ST_SPK_MAIN);
    spk->starts = s16(s, ST_SPK_STARTS);
}

/* The sections from ST_SECTIONS on, each by its id; unknown ids skipped */
static int parseSections(const uint8_t *payload, size_t len,
                         struct dspStatus *st)
{
    size_t at = ST_SECTIONS;
    while ((at + ST_SEC_HDR) <= len) {
        struct section s;
        s.body = &payload[at + ST_SEC_HDR];
        s.len = payload[at + ST_SEC_LEN];
        if ((at + ST_SEC_HDR + s.len) > len)
            return -EINVAL;

        switch (payload[at + ST_SEC_ID]) {
            case STS_PHY:
                s.base = ST_PHY_SEC;
                parsePhy(&s, &st->phy);
                st->hasPhy = true;
                break;
            case STS_VOC:
                s.base = ST_VOC_SEC;
                parseVoc(&s, &st->voc);
                st->hasVoc = true;
                break;
            case STS_FSK:
                s.base = ST_FSK_SEC;
                parseFsk(&s, &st->fsk);
                st->hasFsk = true;
                break;
            case STS_SPK:
                s.base = ST_SPK_SEC;
                parseSpk(&s, &st->spk);
                st->hasSpk = true;
                break;
            case STS_DAC:
                s.base = ST_DAC_SEC;
                st->spk.dacL = s32(&s, ST_DAC_L);
                st->spk.dacR = s32(&s, ST_DAC_R);
                st->hasDac = true;
                break;
            default:
                break;
        }
        at += ST_SEC_HDR + s.len;
    }
    return 0;
}

int dspM17_parseStatus(const uint8_t *payload, size_t len, struct dspStatus *st)
{
    if (len < ST_LEN_0_2)
        return -EINVAL;

    memset(st, 0, sizeof(*st));
    st->major = payload[ST_PROTO];
    st->minor = payload[ST_PROTO + 1];
    st->mode = payload[ST_MODE];
    st->flags = payload[ST_FLAGS];
    st->i2s2Hz = le16(&payload[ST_I2S2_HZ]);
    st->mcbspFrames = le32(&payload[ST_MCBSP_FRAMES]);
    st->i2s2Frames = le32(&payload[ST_I2S2_FRAMES]);
    st->overruns = le16(&payload[ST_RX_OVERRUNS]);
    st->underruns = le16(&payload[ST_TX_UNDERRUNS]);
    st->linkErrors = le16(&payload[ST_LINK_ERRORS]);
    st->capDrops = le16(&payload[ST_CAP_DROPS]);
    if (len < ST_LEN_0_3)
        return 0;

    st->extended = true;
    st->linkDrops = le16(&payload[ST_LINK_DROPS]);
    st->rxsDrops = le16(&payload[ST_RXS_DROPS]);
    st->txsGaps = le16(&payload[ST_TXS_GAPS]);
    for (size_t b = 0; b < 2; b++) {
        st->locks[b] = le16(&payload[ST_M17_LOCKS + 2 * b]);
        st->verified[b] = le16(&payload[ST_M17_VERIFIED + 2 * b]);
        st->held[b] = le16(&payload[ST_M17_DROPS + 2 * b]);
    }
    st->pol = le16(&payload[ST_M17_POL]);
    if (len < ST_LEN_0_5)
        return 0;

    st->flash = true;
    st->flashCrc = le32(&payload[ST_FLASH_CRC]);
    if (len < ST_LEN_0_6V)
        return 0;

    st->pcm = true;
    st->pcmState = le16(&payload[ST_PCM_STATE]);
    st->pcmFill = le16(&payload[ST_PCM_FILL]);
    st->pcmFrames = le32(&payload[ST_PCM_FRAMES]);
    st->pcmDrops = le16(&payload[ST_PCM_DROPS]);
    st->pcmUnderruns = le16(&payload[ST_PCM_UNDERRUNS]);
    st->pcmGaps = le16(&payload[ST_PCM_GAPS]);
    st->micFrames = le32(&payload[ST_MIC_FRAMES]);
    st->micDrops = le16(&payload[ST_MIC_DROPS]);
    if ((len <= ST_SECTIONS) || (st->major != 0) || (st->minor < 7))
        return 0;

    return parseSections(payload, len, st);
}

size_t dspM17_fitStatus(const uint8_t *payload, size_t len, size_t room)
{
    if (len <= room)
        return len;

    // The fixed fields, then the sections while each fits whole
    size_t at = ST_SECTIONS;
    if (room < at)
        return room;
    while ((at + ST_SEC_HDR) <= len) {
        const size_t next = at + ST_SEC_HDR + payload[at + ST_SEC_LEN];
        if (next > room)
            break;
        at = next;
    }
    return at;
}

int dspM17_parseNak(const uint8_t *payload, size_t len, uint8_t *op,
                    uint8_t *reason)
{
    if (len != 2)
        return -EINVAL;

    *op = payload[0];
    *reason = payload[1];
    return 0;
}

size_t dspM17_buildTx(uint8_t *out, uint8_t seq, const uint8_t *dibits,
                      size_t nsym)
{
    if ((nsym == 0) || (nsym > TX_MAX_SYMBOLS))
        return 0;

    const size_t nbytes = (nsym + 3) / 4;
    const size_t payload = TXS_DIBITS + nbytes;

    out[0] = (uint8_t)(payload + 2); /* LEN: OP, payload, terminator */
    out[1] = OP_TX_SYMBOLS;
    out[2 + TXS_SEQ] = seq;
    out[2 + TXS_COUNT] = (uint8_t)nsym;
    memcpy(&out[2 + TXS_DIBITS], dibits, nbytes);
    out[2 + payload] = 0xFF;

    return payload + 3;
}

size_t dspPcm_build(uint8_t *out, uint16_t seq, const int16_t *samples)
{
    out[0] = 0xA5; /* LEN: OP, 3-byte header, 160 bytes, FF */
    out[1] = OP_PCM_IN;
    out[2] = 0x00;
    out[3] = (uint8_t)(seq >> 8);
    out[4] = (uint8_t)seq;
    for (size_t i = 0; i < DSPPCM_SAMPLES; i++) {
        const uint16_t v = (uint16_t)samples[i];
        out[5 + 2 * i] = (uint8_t)v;
        out[6 + 2 * i] = (uint8_t)(v >> 8);
    }
    out[DSPPCM_FRAME_LEN - 1] = 0xFF;

    return DSPPCM_FRAME_LEN;
}

int dspPcm_parseMic(const uint8_t *payload, size_t len, int16_t *samples,
                    uint16_t *seq)
{
    if (len != DSPPCM_MIC_PAYLOAD)
        return -EINVAL;

    *seq = (uint16_t)((payload[2] << 8) | payload[3]);
    for (size_t i = 0; i < DSPPCM_SAMPLES; i++)
        samples[i] = (int16_t)le16(&payload[4 + 2 * i]);

    return 0;
}
