/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "tuner_store.h"
#include "core/crc.h"
#include "core/nvmem_access.h"
#include "core/state.h"

/*
 * The record, little-endian, at the start of its partition (nvmem_ID5100.c:
 * 80 bytes at 0x0B0 of the radio area, up to the settings at 0x100).
 *
 * Layout 3, 76 bytes: tag "T2", the layout, flags (bit 0 selected, bit 1
 * dual RX), the selected tuner, the other tuner, then CRC-16/CCITT-FALSE
 * over all before it. A tuner is TUNER_LEN bytes: its mode with bit 7 set
 * if bank enabled, its channel index u16, its bank u16, then its channel
 * and its VFO, CHANNEL_LEN bytes each (putChannel()).
 *
 * Layout 2, 73 bytes, had all of the other tuner but only the selected
 * tuner's channel, in 20-byte channels: it is still read, then rewritten as
 * layout 3.
 *
 * The selected tuner's VFO is also the VFO vfo.c saves, but on its own
 * schedule: kept here as well, both tuners come back from one write, and a
 * restart between the two saves cannot pair one tuner with itself.
 */
enum {
    PARTITION = 4,
    PARTITION_LEN = 80,
    LAYOUT = 3,
    CHANNEL_LEN = 15,
    TUNER_LEN = 5 + 2 * CHANNEL_LEN,
    HEAD_LEN = 4,
    RECORD_LEN = HEAD_LEN + 2 * TUNER_LEN + 2,
    LAYOUT2 = 2,
    CHANNEL2_LEN = 20,
    HEAD2_LEN = 11,
    RECORD2_LEN = HEAD2_LEN + 3 * CHANNEL2_LEN + 2,
    SAVE_AFTER_MS = 3000,
};

/* The record must fit its partition: this fails to compile otherwise */
typedef char tunerStore_recordFits[(RECORD_LEN <= PARTITION_LEN) ? 1 : -1];

/** The fields of one tuner, wherever the state keeps them. */
struct tunerRef {
    channel_t *channel;
    channel_t *vfo;
    uint16_t *index;
    uint16_t *bank;
    uint8_t *mode;
    bool *bankEnabled;
};

static uint8_t saved[RECORD_LEN];
static uint8_t pending[RECORD_LEN];
static long long changedAt;

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return get16(p) | ((uint32_t)get16(p + 2) << 16);
}

/**
 * What of a channel a tuner keeps: frequencies, mode, power, tones. The
 * power is kept in mW up to 65535: the ID-5100 tops out at 50 W.
 */
static void putChannel(uint8_t *p, const channel_t *ch)
{
    const uint32_t mw = (ch->power > 0xFFFFu) ? 0xFFFFu : ch->power;

    put32(&p[0], ch->rx_frequency);
    put32(&p[4], ch->tx_frequency);
    put16(&p[8], (uint16_t)mw);
    p[10] = ch->mode;
    p[11] = (uint8_t)(ch->bandwidth | (ch->rx_only << 2) | (ch->m17_can << 3));
    p[12] = ch->sqlLevel;
    p[13] = (uint8_t)(ch->fm.rxToneEn | (ch->fm.rxTone << 1));
    p[14] = (uint8_t)(ch->fm.txToneEn | (ch->fm.txTone << 1));
}

static void getChannel(const uint8_t *p, channel_t *ch)
{
    ch->rx_frequency = get32(&p[0]);
    ch->tx_frequency = get32(&p[4]);
    ch->power = get16(&p[8]);
    ch->mode = p[10];
    ch->bandwidth = p[11] & 3u;
    ch->rx_only = (p[11] >> 2) & 1u;
    ch->m17_can = (p[11] >> 3) & 15u;
    ch->sqlLevel = p[12];
    ch->fm.rxToneEn = p[13] & 1u;
    ch->fm.rxTone = p[13] >> 1;
    ch->fm.txToneEn = p[14] & 1u;
    ch->fm.txTone = p[14] >> 1;
}

/** A channel as layout 2 kept it, 20 bytes. */
static void getChannel2(const uint8_t *p, channel_t *ch)
{
    ch->rx_frequency = get32(&p[0]);
    ch->tx_frequency = get32(&p[4]);
    ch->mode = p[8];
    ch->bandwidth = p[9];
    ch->power = get32(&p[10]);
    ch->sqlLevel = p[14];
    ch->fm.rxToneEn = p[15] & 1u;
    ch->fm.txToneEn = (p[15] >> 1) & 1u;
    ch->fm.rxTone = p[16];
    ch->fm.txTone = p[17];
    ch->m17_can = p[18];
    ch->rx_only = p[19];
}

static struct tunerRef selectedTuner()
{
    struct tunerRef t = {
        &state.channel, &state.vfo_channel, &state.channel_index,
        &state.bank,    &state.tuner_mode,  &state.bank_enabled,
    };
    return t;
}

static struct tunerRef otherTuner()
{
    struct tunerRef t = {
        &state.alt.channel, &state.alt.vfo_channel, &state.alt.channel_index,
        &state.alt.bank,    &state.alt.tuner_mode,  &state.alt.bank_enabled,
    };
    return t;
}

static void putTuner(uint8_t *p, const struct tunerRef *t)
{
    p[0] = (uint8_t)((*t->mode & 0x7Fu) | (*t->bankEnabled ? 0x80u : 0u));
    put16(&p[1], *t->index);
    put16(&p[3], *t->bank);
    putChannel(&p[5], t->channel);
    putChannel(&p[5 + CHANNEL_LEN], t->vfo);
}

static void getTuner(const uint8_t *p, const struct tunerRef *t)
{
    *t->mode = p[0] & 0x7Fu;
    *t->bankEnabled = (p[0] & 0x80u) != 0;
    *t->index = get16(&p[1]);
    *t->bank = get16(&p[3]);
    getChannel(&p[5], t->channel);
    getChannel(&p[5 + CHANNEL_LEN], t->vfo);
}

static bool crcValid(const uint8_t *r, size_t len)
{
    return get16(&r[len - 2]) == crc_ccittFalse(r, len - 2);
}

static void encode(uint8_t *r)
{
    const struct tunerRef sel = selectedTuner();
    const struct tunerRef other = otherTuner();

    memset(r, 0, RECORD_LEN);
    r[0] = 'T';
    r[1] = '2';
    r[2] = LAYOUT;
    r[3] = (uint8_t)((state.selected & 1u) | (state.dualRx ? 2u : 0u));
    putTuner(&r[HEAD_LEN], &sel);
    putTuner(&r[HEAD_LEN + TUNER_LEN], &other);
    put16(&r[RECORD_LEN - 2], crc_ccittFalse(r, RECORD_LEN - 2));
}

/** Restore a layout 3 record. The caller holds the state. */
static void restore(const uint8_t *r)
{
    const struct tunerRef sel = selectedTuner();
    const struct tunerRef other = otherTuner();

    state.selected = r[3] & 1u;
    state.dualRx = (r[3] & 2u) != 0;
    getTuner(&r[HEAD_LEN], &sel);
    getTuner(&r[HEAD_LEN + TUNER_LEN], &other);
}

/**
 * Restore a layout 2 record: the other tuner whole, the selected tuner's
 * channel, and its VFO from it while it is in VFO mode. The caller holds
 * the state.
 */
static void restore2(const uint8_t *r)
{
    state.selected = r[3] & 1u;
    state.dualRx = (r[4] != 0);
    state.alt.tuner_mode = r[5];
    state.alt.bank_enabled = (r[6] != 0);
    state.alt.channel_index = get16(&r[7]);
    state.alt.bank = get16(&r[9]);
    getChannel2(&r[HEAD2_LEN], &state.alt.channel);
    getChannel2(&r[HEAD2_LEN + CHANNEL2_LEN], &state.alt.vfo_channel);
    getChannel2(&r[HEAD2_LEN + 2 * CHANNEL2_LEN], &state.channel);
    if (state.tuner_mode == VFO)
        getChannel2(&r[HEAD2_LEN + 2 * CHANNEL2_LEN], &state.vfo_channel);
}

void tunerStore_load()
{
    uint8_t r[RECORD_LEN > RECORD2_LEN ? RECORD_LEN : RECORD2_LEN];

    if ((nvm_read(0, PARTITION, 0, r, sizeof(r)) < 0) || (r[0] != 'T')
        || (r[1] != '2'))
        return;

    const bool v3 = (r[2] == LAYOUT) && crcValid(r, RECORD_LEN);
    const bool v2 = (r[2] == LAYOUT2) && crcValid(r, RECORD2_LEN);
    if (!v3 && !v2)
        return;

    pthread_mutex_lock(&state_mutex);
    if (v3)
        restore(r);
    else
        restore2(r);
    encode(pending);
    pthread_mutex_unlock(&state_mutex);

    // A layout 3 record is what is saved; a layout 2 one is rewritten now
    memcpy(saved, pending, sizeof(saved));
    if (v2 && (nvm_write(0, PARTITION, 0, pending, sizeof(pending)) < 0))
        memset(saved, 0, sizeof(saved));
}

void tunerStore_task(long long now)
{
    uint8_t r[RECORD_LEN];

    pthread_mutex_lock(&state_mutex);
    encode(r);
    pthread_mutex_unlock(&state_mutex);

    if (memcmp(r, pending, sizeof(r)) != 0) {
        memcpy(pending, r, sizeof(pending));
        changedAt = now;
    }

    if ((memcmp(pending, saved, sizeof(saved)) == 0)
        || ((now != 0) && ((now - changedAt) < SAVE_AFTER_MS)))
        return;

    if (nvm_write(0, PARTITION, 0, pending, sizeof(pending)) == 0)
        memcpy(saved, pending, sizeof(saved));
}
