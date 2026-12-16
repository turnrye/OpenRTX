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
 * The record, little-endian, at the start of its partition (nvmem_ID5100.c):
 * tag "T2", the layout, selected, dual RX, the other tuner's mode, bank
 * enabled, channel index u16, bank u16, its channel and its VFO, then the
 * selected tuner's channel (each CHANNEL_LEN bytes, below), then
 * CRC-16/CCITT-FALSE over all before it.
 *
 * The selected tuner's channel is also the VFO vfo.c saves, but on its own
 * schedule: kept here as well, both tuners come back from one write, and a
 * restart between the two saves cannot pair one tuner with itself.
 */
enum {
    PARTITION = 4,
    LAYOUT = 2,
    CHANNEL_LEN = 20,
    HEAD_LEN = 11,
    RECORD_LEN = HEAD_LEN + 3 * CHANNEL_LEN + 2,
    SAVE_AFTER_MS = 3000,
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

/** What of a channel a tuner keeps: frequencies, mode, power, tones. */
static void putChannel(uint8_t *p, const channel_t *ch)
{
    put32(&p[0], ch->rx_frequency);
    put32(&p[4], ch->tx_frequency);
    p[8] = ch->mode;
    p[9] = ch->bandwidth;
    put32(&p[10], ch->power);
    p[14] = ch->sqlLevel;
    p[15] = (uint8_t)(ch->fm.rxToneEn | (ch->fm.txToneEn << 1));
    p[16] = ch->fm.rxTone;
    p[17] = ch->fm.txTone;
    p[18] = ch->m17_can;
    p[19] = ch->rx_only;
}

static void getChannel(const uint8_t *p, channel_t *ch)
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

static void encode(uint8_t *r)
{
    memset(r, 0, RECORD_LEN);
    r[0] = 'T';
    r[1] = '2';
    r[2] = LAYOUT;
    r[3] = state.selected;
    r[4] = state.dualRx ? 1u : 0u;
    r[5] = state.alt.tuner_mode;
    r[6] = state.alt.bank_enabled ? 1u : 0u;
    put16(&r[7], state.alt.channel_index);
    put16(&r[9], state.alt.bank);
    putChannel(&r[HEAD_LEN], &state.alt.channel);
    putChannel(&r[HEAD_LEN + CHANNEL_LEN], &state.alt.vfo_channel);
    putChannel(&r[HEAD_LEN + 2 * CHANNEL_LEN], &state.channel);
    put16(&r[RECORD_LEN - 2], crc_ccittFalse(r, RECORD_LEN - 2));
}

void tunerStore_load()
{
    uint8_t r[RECORD_LEN];

    if ((nvm_read(0, PARTITION, 0, r, sizeof(r)) < 0) || (r[0] != 'T')
        || (r[1] != '2') || (r[2] != LAYOUT)
        || (get16(&r[RECORD_LEN - 2]) != crc_ccittFalse(r, RECORD_LEN - 2)))
        return;

    pthread_mutex_lock(&state_mutex);
    state.selected = r[3] & 1u;
    state.dualRx = (r[4] != 0);
    state.alt.tuner_mode = r[5];
    state.alt.bank_enabled = (r[6] != 0);
    state.alt.channel_index = get16(&r[7]);
    state.alt.bank = get16(&r[9]);
    getChannel(&r[HEAD_LEN], &state.alt.channel);
    getChannel(&r[HEAD_LEN + CHANNEL_LEN], &state.alt.vfo_channel);
    getChannel(&r[HEAD_LEN + 2 * CHANNEL_LEN], &state.channel);
    if (state.tuner_mode == VFO)
        getChannel(&r[HEAD_LEN + 2 * CHANNEL_LEN], &state.vfo_channel);
    pthread_mutex_unlock(&state_mutex);

    memcpy(saved, r, sizeof(saved));
    memcpy(pending, r, sizeof(pending));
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
