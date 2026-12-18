/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The id5100-dsp firmware's FSK feature over the DSP link, see dsp_fsk.h.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "dsp_fsk.h"
#include "dsp_host.h"
#include "dsp_proto.h"
#include "interfaces/delays.h"

#define RX_RING 1024u /* samples: 2 s at 500 S/s, 0.17 s at 6 kS/s */
#define FSK_LEVELS_FRAME (4 + 2 * DSPFSK_LEVELS_AT_MAX + 1)
#define FSK_LOAD_FRAME (6 + DSPFSK_LOAD_MAX / 2 + 1)

/* From the receive interrupt */
static uint8_t stRaw[FS_LEN];
static volatile uint16_t stCount;
static volatile uint16_t nakCount;
static volatile uint8_t nakReason;

/* On the heap while the discriminator streams: 2 KB the RAM cannot keep
 * for good (the static RAM budget, linker_script.ld) */
static int16_t *volatile rxRing;
static volatile uint16_t rxHead, rxTail; /* ISR writes head, thread tail */
static volatile bool rxOn;
static volatile uint8_t rxBand;
static volatile uint16_t rxSeq;
static volatile bool rxSeqValid;
static volatile uint16_t rxGaps;

static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

bool dspFsk_parseState(const uint8_t *p, size_t n, struct dspFskState *st)
{
    if (n < FS_LEN)
        return false;

    st->feature = p[FS_FEATURE];
    st->state = p[FS_STATE];
    st->reason = p[FS_REASON];
    st->nlevels = p[FS_NLEVELS];
    st->played = (uint32_t)le16(&p[FS_PLAYED])
               | ((uint32_t)le16(&p[FS_PLAYED + 2]) << 16);
    st->loaded = le16(&p[FS_LOADED]);
    st->crc = le16(&p[FS_CRC]);
    st->txHz = le16(&p[FS_TX_HZ]);
    st->capacity = le16(&p[FS_CAPACITY]);
    st->rxRate = le16(&p[FS_RX_RATE]);
    st->rxDrops = le16(&p[FS_RX_DROPS]);
    st->clamps = le16(&p[FS_CLAMPS]);
    st->underruns = le16(&p[FS_UNDERRUNS]);
    return true;
}

size_t dspFsk_buildLoad(uint8_t *f, uint16_t offset, const uint8_t *packed,
                        uint16_t count)
{
    const size_t bytes = (count + 1u) / 2u;

    if ((count > DSPFSK_LOAD_MAX) || ((offset & 1u) != 0))
        return 0;

    f[0] = (uint8_t)(6u + bytes); /* OP, offset, count, bytes, 0xFF */
    f[1] = OP_FSK_LOAD;
    f[2] = (uint8_t)(offset & 0xFFu);
    f[3] = (uint8_t)(offset >> 8);
    f[4] = (uint8_t)(count & 0xFFu);
    f[5] = (uint8_t)(count >> 8);
    if (bytes != 0)
        memcpy(&f[6], packed, bytes);
    f[6 + bytes] = 0xFF;
    return 7u + bytes;
}

size_t dspFsk_buildLoad8(uint8_t *f, uint16_t offset, const uint8_t *syms,
                         uint16_t count)
{
    if (count > DSPFSK_LOAD8_MAX)
        return 0;
    for (uint16_t i = 0; i < count; i++) {
        if (syms[i] >= DSPFSK_MAX_LEVELS2)
            return 0;
    }

    f[0] = (uint8_t)(6u + count); /* OP, offset, count, bytes, 0xFF */
    f[1] = OP_FSK_LOAD8;
    f[2] = (uint8_t)(offset & 0xFFu);
    f[3] = (uint8_t)(offset >> 8);
    f[4] = (uint8_t)(count & 0xFFu);
    f[5] = (uint8_t)(count >> 8);
    if (count != 0)
        memcpy(&f[6], syms, count);
    f[6 + count] = 0xFF;
    return 7u + count;
}

bool dspFsk_period(uint32_t ns, uint16_t *whole, uint16_t *frac)
{
    /* units of 1/48000 s in Q16: ns * 48000 * 65536 / 1e9 */
    const uint64_t q16 = ((uint64_t)ns * 3145728u + 500000u) / 1000000u;
    if ((q16 < 0x10000u) || (q16 > 0xFFFFFFFFu))
        return false;

    *whole = (uint16_t)(q16 >> 16);
    *frac = (uint16_t)(q16 & 0xFFFFu);
    return true;
}

uint16_t dspFsk_crcByte(uint16_t crc, uint8_t b)
{
    crc ^= (uint16_t)(b << 8);
    for (int i = 0; i < 8; i++)
        crc = (uint16_t)((crc & 0x8000u) ? ((unsigned)(crc << 1) ^ 0x1021u) :
                                           (unsigned)(crc << 1));

    return crc;
}

void dspFsk_rxIsr(uint8_t op, const uint8_t *p, uint8_t n)
{
    if (op == OP_FSK_STATE) {
        if (n >= FS_LEN) {
            memcpy(stRaw, p, FS_LEN);
            stCount++;
        }
        return;
    }

    if (op == OP_NAK) {
        /* [op][reason]: ours only */
        if ((n >= 2) && (p[0] >= OP_FSK_FIRST) && (p[0] <= OP_FSK_LAST)) {
            nakReason = p[1];
            nakCount++;
        }
        return;
    }

    if ((op != OP_FSK_RX) || (n < 4) || !rxOn || (rxRing == NULL)
        || (p[0] != rxBand))
        return;

    /* [band][seq le16][n][samples] */
    const uint16_t seq = le16(&p[1]);
    uint8_t count = p[3];
    if ((size_t)(4u + 2u * count) > n)
        count = (uint8_t)((n - 4u) / 2u);
    if (rxSeqValid && (seq != (uint16_t)(rxSeq + 1u)))
        rxGaps++;
    rxSeq = seq;
    rxSeqValid = true;

    const uint16_t used = (uint16_t)((rxHead - rxTail) % RX_RING);
    if ((RX_RING - 1u - used) < count) {
        rxGaps++; /* the reader fell behind: the frame is lost whole */
        return;
    }

    uint16_t h = rxHead;
    const uint8_t *s = &p[4];
    for (uint8_t i = 0; i < count; i++) {
        rxRing[h] = (int16_t)(s[0] | (s[1] << 8));
        s += 2;
        h = (uint16_t)((h + 1u) % RX_RING);
    }
    rxHead = h;
}

uint16_t dspFsk_lastState(struct dspFskState *st)
{
    const uint16_t count = stCount;
    if (count == 0) {
        memset(st, 0, sizeof(*st));
    } else {
        uint8_t raw[FS_LEN];
        memcpy(raw, stRaw, FS_LEN);
        (void)dspFsk_parseState(raw, FS_LEN, st);
    }

    return count;
}

int dspFsk_info(struct dspFskState *st, unsigned timeoutMs)
{
    static const uint8_t f[] = { 0x02, OP_FSK_INFO, 0xFF };

    memset(st, 0, sizeof(*st));
    const uint16_t mark = stCount;
    const int ret = dspHost_ortxSend(f, sizeof(f));
    if (ret < 0)
        return ret;

    /* The reply needs the MAIN's clocks: pump the requests meanwhile */
    const long long end = getTick() + timeoutMs;
    while ((stCount == mark) && (getTick() < end)) {
        dspHost_pump();
        sleepFor(0, 1);
    }
    if (stCount == mark)
        return -ENOTSUP;

    (void)dspFsk_lastState(st);
    return (st->feature != 0) ? 0 : -ENOTSUP;
}

int dspFsk_txSetup(uint32_t periodNs, uint32_t rampNs, uint16_t tauMs,
                   uint32_t maxMs, bool wide)
{
    uint16_t whole, frac;
    const uint64_t ramp = ((uint64_t)rampNs * 48u + 500000u) / 1000000u;
    if (!dspFsk_period(periodNs, &whole, &frac) || (ramp > 0xFFFFu))
        return -EINVAL;

    const uint8_t pn[] = { PARAM_FSK_TX_HZ,       PARAM_FSK_PERIOD,
                           PARAM_FSK_PERIOD_FRAC, PARAM_FSK_RAMP,
                           PARAM_FSK_TAU_MS,      PARAM_FSK_MAX_MS };
    const uint16_t pv[] = { 0,     whole,
                            frac,  (uint16_t)ramp,
                            tauMs, (uint16_t)(maxMs & 0xFFFFu) };
    int ret = 0;
    /* The ceiling's high half first (feature 2), always, so the last
     * play's never lingers; a feature-1 DSP never sees the parameter it
     * would refuse, and its ceiling stays under 65.5 s */
    if (wide)
        ret = dspHost_ortxParam(PARAM_FSK_MAX_MS_HI, (uint16_t)(maxMs >> 16));
    else if (maxMs > 0xFFFFu)
        return -EINVAL;
    for (size_t i = 0; (i < sizeof(pn)) && (ret == 0); i++)
        ret = dspHost_ortxParam(pn[i], pv[i]);
    if (ret == 0)
        ret = dspHost_borrow(MODE_FSK_TX);
    if (ret == 0)
        ret = dspFsk_load(0, NULL, 0); /* an empty table */

    return ret;
}

int dspFsk_load(uint16_t offset, const uint8_t *packed, uint16_t count)
{
    uint8_t f[FSK_LOAD_FRAME];
    const size_t n = dspFsk_buildLoad(f, offset, packed, count);
    if (n == 0)
        return -EINVAL;

    return dspHost_ortxSend(f, (uint8_t)n);
}

int dspFsk_load8(uint16_t offset, const uint8_t *syms, uint16_t count)
{
    uint8_t f[7 + DSPFSK_LOAD8_MAX];
    const size_t n = dspFsk_buildLoad8(f, offset, syms, count);
    if (n == 0)
        return -EINVAL;

    return dspHost_ortxSend(f, (uint8_t)n);
}

/** OP_FSK_LEVELS_AT: levels[first .. first + n - 1]. */
static int levelsAt(const int16_t *levels, uint8_t first, uint8_t n)
{
    uint8_t f[FSK_LEVELS_FRAME];

    f[0] = (uint8_t)(4u + 2u * n); /* OP, first, n, levels, 0xFF */
    f[1] = OP_FSK_LEVELS_AT;
    f[2] = first;
    f[3] = n;
    for (uint8_t i = 0; i < n; i++) {
        f[4 + 2 * i] = (uint8_t)((uint16_t)levels[i] & 0xFFu);
        f[5 + 2 * i] = (uint8_t)((uint16_t)levels[i] >> 8);
    }
    f[4 + 2 * n] = 0xFF;
    return dspHost_ortxSend(f, (uint8_t)(5u + 2u * n));
}

int dspFsk_levels(const int16_t *levels, uint8_t n)
{
    uint8_t f[FSK_LEVELS_FRAME];

    if ((n == 0) || (n > DSPFSK_MAX_LEVELS2))
        return -EINVAL;
    if (n > DSPFSK_MAX_LEVELS) {
        /* Feature 2: in chunks, levels[0..] first (it sets the count) */
        int ret = 0;
        for (uint8_t first = 0; (first < n) && (ret == 0);
             first = (uint8_t)(first + DSPFSK_LEVELS_AT_MAX)) {
            const uint8_t k = (uint8_t)(((n - first) > DSPFSK_LEVELS_AT_MAX) ?
                                            DSPFSK_LEVELS_AT_MAX :
                                            (n - first));
            ret = levelsAt(&levels[first], first, k);
        }
        return ret;
    }

    f[0] = (uint8_t)(3u + 2u * n); /* OP, n, levels, 0xFF */
    f[1] = OP_FSK_LEVELS;
    f[2] = n;
    for (uint8_t i = 0; i < n; i++) {
        f[3 + 2 * i] = (uint8_t)((uint16_t)levels[i] & 0xFFu);
        f[4 + 2 * i] = (uint8_t)((uint16_t)levels[i] >> 8);
    }
    f[3 + 2 * n] = 0xFF;
    return dspHost_ortxSend(f, (uint8_t)(4u + 2u * n));
}

int dspFsk_go(uint16_t count, uint16_t repeat)
{
    const uint8_t f[] = { 0x07,
                          OP_FSK_GO,
                          0,
                          (uint8_t)(count & 0xFFu),
                          (uint8_t)(count >> 8),
                          (uint8_t)(repeat & 0xFFu),
                          (uint8_t)(repeat >> 8),
                          0xFF };

    return dspHost_ortxSend(f, sizeof(f));
}

int dspFsk_stop(void)
{
    static const uint8_t f[] = {
        0x07, OP_FSK_GO, FSK_GO_STOP, 0, 0, 0, 0, 0xFF
    };

    return dspHost_ortxSend(f, sizeof(f));
}

uint16_t dspFsk_naks(uint8_t *reason)
{
    if (reason != NULL)
        *reason = nakReason;

    return nakCount;
}

int dspFsk_rxStart(uint8_t band, uint16_t decim, bool invert)
{
    rxOn = false;
    if (rxRing == NULL)
        rxRing = (int16_t *)malloc(RX_RING * sizeof(int16_t));
    if (rxRing == NULL)
        return -ENOMEM;
    rxTail = rxHead;
    rxSeqValid = false;
    rxGaps = 0;
    rxBand = band & 1u;

    int ret = dspHost_ortxParam(PARAM_FSK_RX_BAND, rxBand);
    if (ret == 0)
        ret = dspHost_ortxParam(PARAM_FSK_RX_DECIM, decim);
    if (ret == 0)
        ret = dspHost_ortxParam(PARAM_FSK_RX_INVERT, invert ? 1 : 0);
    if (ret == 0) {
        rxOn = true;
        ret = dspHost_borrow(MODE_FSK_RX);
    }
    if (ret != 0)
        rxOn = false;

    return ret;
}

size_t dspFsk_rxRead(int16_t *out, size_t max, uint16_t *gaps)
{
    size_t n = 0;
    uint16_t t = rxTail;
    const uint16_t h = rxHead;

    while ((rxRing != NULL) && (t != h) && (n < max)) {
        out[n++] = rxRing[t];
        t = (uint16_t)((t + 1u) % RX_RING);
    }
    rxTail = t;
    if (gaps != NULL)
        *gaps = rxGaps;

    return n;
}

void dspFsk_release(void)
{
    rxOn = false;
    dspHost_giveBack();

    /* The ring back to the heap; the interrupt fills it only under rxOn */
#ifdef __RX__
    __asm volatile("clrpsw i" ::: "memory");
#endif
    int16_t *ring = rxRing;
    rxRing = NULL;
#ifdef __RX__
    __asm volatile("setpsw i" ::: "memory");
#endif
    free(ring);
}
