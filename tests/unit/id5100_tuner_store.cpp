/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>

extern "C" {
#include "core/crc.h"
#include "core/nvmem_access.h"
#include "core/state.h"
#include "platform/targets/ID5100_main/tuner_store.h"
}

// The state tuner_store.c works on, and its partition (4, 80 bytes)
extern "C" {
state_t state;
pthread_mutex_t state_mutex = PTHREAD_MUTEX_INITIALIZER;
}

static uint8_t part[80];
static unsigned writes;

extern "C" int nvm_read(const uint32_t idx, const uint32_t p, uint32_t offset,
                        void *data, size_t len)
{
    if ((idx != 0) || (p != 4) || (offset + len > sizeof(part)))
        return -EINVAL;

    memcpy(data, &part[offset], len);
    return 0;
}

extern "C" int nvm_write(const uint32_t idx, const uint32_t p, uint32_t offset,
                         const void *data, size_t len)
{
    if ((idx != 0) || (p != 4) || (offset + len > sizeof(part)))
        return -EINVAL;

    memcpy(&part[offset], data, len);
    writes++;
    return 0;
}

static channel_t chan(uint32_t hz, uint8_t sql)
{
    channel_t c;
    memset(&c, 0, sizeof(c));
    c.mode = OPMODE_FM;
    c.bandwidth = BW_25;
    c.rx_frequency = hz;
    c.tx_frequency = hz - 600000;
    c.power = 50000;
    c.sqlLevel = sql;
    c.fm.rxToneEn = 1;
    c.fm.rxTone = 12;
    c.fm.txToneEn = 1;
    c.fm.txTone = 37;
    c.m17_can = 5;
    return c;
}

static bool same(const channel_t &a, const channel_t &b)
{
    return (a.rx_frequency == b.rx_frequency)
        && (a.tx_frequency == b.tx_frequency) && (a.mode == b.mode)
        && (a.bandwidth == b.bandwidth) && (a.power == b.power)
        && (a.sqlLevel == b.sqlLevel) && (a.fm.rxToneEn == b.fm.rxToneEn)
        && (a.fm.rxTone == b.fm.rxTone) && (a.fm.txToneEn == b.fm.txToneEn)
        && (a.fm.txTone == b.fm.txTone) && (a.m17_can == b.m17_can)
        && (a.rx_only == b.rx_only);
}

/// Tuner A in memory mode with a VFO other than its channel, B on its VFO
static void setTuners()
{
    memset(&state, 0, sizeof(state));
    state.selected = 1;
    state.dualRx = true;
    state.tuner_mode = CH;
    state.bank_enabled = true;
    state.channel_index = 7;
    state.bank = 2;
    state.channel = chan(145500000, 3);
    state.vfo_channel = chan(146520000, 4);
    state.alt.tuner_mode = VFO;
    state.alt.bank_enabled = false;
    state.alt.channel_index = 300;
    state.alt.bank = 0;
    state.alt.channel = chan(446006250, 5);
    state.alt.vfo_channel = chan(446006250, 5);
    state.alt.channel.rx_only = 1;
}

/// Save setTuners()'s tuners, whatever the store last saved
static void saveTuners()
{
    memset(&state, 0, sizeof(state));
    tunerStore_task(0);
    setTuners();
    tunerStore_task(0);
}

static void checkTuners()
{
    state_t want;
    const state_t got = state;
    setTuners();
    want = state;
    state = got;

    REQUIRE(state.selected == want.selected);
    REQUIRE(state.dualRx == want.dualRx);
    REQUIRE(state.tuner_mode == want.tuner_mode);
    REQUIRE(state.bank_enabled == want.bank_enabled);
    REQUIRE(state.channel_index == want.channel_index);
    REQUIRE(state.bank == want.bank);
    REQUIRE(same(state.channel, want.channel));
    REQUIRE(same(state.vfo_channel, want.vfo_channel));
    REQUIRE(state.alt.tuner_mode == want.alt.tuner_mode);
    REQUIRE(state.alt.bank_enabled == want.alt.bank_enabled);
    REQUIRE(state.alt.channel_index == want.alt.channel_index);
    REQUIRE(state.alt.bank == want.alt.bank);
    REQUIRE(same(state.alt.channel, want.alt.channel));
    REQUIRE(same(state.alt.vfo_channel, want.alt.vfo_channel));
}

TEST_CASE("ID-5100 tuner record keeps both tuners whole", "[id5100][tuner]")
{
    memset(part, 0xFF, sizeof(part));
    saveTuners();
    REQUIRE(part[0] == 'T');
    REQUIRE(part[2] == 3);
    REQUIRE(part[76] == 0xFF); // 76 bytes, within its 80

    memset(&state, 0, sizeof(state));
    tunerStore_load();
    checkTuners();
    REQUIRE(state.channel.rx_frequency != state.vfo_channel.rx_frequency);

    // Nothing changed: nothing to write
    const unsigned w = writes;
    tunerStore_task(0);
    REQUIRE(writes == w);
}

/// A layout 2 record, as the main wrote it before layout 3
static void putLayout2()
{
    static const auto put32 = [](uint8_t *p, uint32_t v) {
        for (int i = 0; i < 4; i++)
            p[i] = static_cast<uint8_t>(v >> (8 * i));
    };
    static const auto putCh = [](uint8_t *p, uint32_t hz, uint8_t sql) {
        memset(p, 0, 20);
        put32(&p[0], hz);
        put32(&p[4], hz);
        p[8] = OPMODE_FM;
        p[9] = BW_25;
        put32(&p[10], 5000);
        p[14] = sql;
    };

    memset(part, 0xFF, sizeof(part));
    uint8_t *r = part;
    r[0] = 'T';
    r[1] = '2';
    r[2] = 2;
    r[3] = 1; // selected
    r[4] = 1; // dual RX
    r[5] = CH;
    r[6] = 1;
    r[7] = 9;
    r[8] = 0;  // channel index 9
    r[9] = 1;
    r[10] = 0; // bank 1
    putCh(&r[11], 430100000, 2);
    putCh(&r[31], 431000000, 6);
    putCh(&r[51], 146940000, 1);
    const uint16_t crc = crc_ccittFalse(r, 71);
    r[71] = static_cast<uint8_t>(crc);
    r[72] = static_cast<uint8_t>(crc >> 8);
}

TEST_CASE("ID-5100 tuner record of layout 2 is read and rewritten as 3",
          "[id5100][tuner]")
{
    putLayout2();
    memset(&state, 0, sizeof(state));
    state.tuner_mode = VFO;
    tunerStore_load();

    REQUIRE(state.selected == 1);
    REQUIRE(state.dualRx);
    REQUIRE(state.alt.tuner_mode == CH);
    REQUIRE(state.alt.bank_enabled);
    REQUIRE(state.alt.channel_index == 9);
    REQUIRE(state.alt.bank == 1);
    REQUIRE(state.alt.channel.rx_frequency == 430100000);
    REQUIRE(state.alt.channel.sqlLevel == 2);
    REQUIRE(state.alt.vfo_channel.rx_frequency == 431000000);
    REQUIRE(state.channel.rx_frequency == 146940000);
    REQUIRE(state.channel.power == 5000);
    REQUIRE(state.vfo_channel.rx_frequency == 146940000);

    // Rewritten at once as layout 3, which reads back the same
    REQUIRE(part[2] == 3);
    const state_t was = state;
    memset(&state, 0, sizeof(state));
    tunerStore_load();
    REQUIRE(state.selected == was.selected);
    REQUIRE(state.alt.channel_index == 9);
    REQUIRE(same(state.alt.channel, was.alt.channel));
    REQUIRE(same(state.alt.vfo_channel, was.alt.vfo_channel));
    REQUIRE(same(state.channel, was.channel));
    REQUIRE(same(state.vfo_channel, was.vfo_channel));
}

TEST_CASE("ID-5100 tuner record with a bad CRC is ignored", "[id5100][tuner]")
{
    memset(part, 0xFF, sizeof(part));
    saveTuners();
    part[20] ^= 0x01;

    memset(&state, 0, sizeof(state));
    state.channel.rx_frequency = 123;
    tunerStore_load();
    REQUIRE(state.channel.rx_frequency == 123);
    REQUIRE(state.selected == 0);
    REQUIRE(state.alt.channel.rx_frequency == 0);

    // Nor is a layout 2 record whose CRC does not hold
    putLayout2();
    part[60] ^= 0x80;
    tunerStore_load();
    REQUIRE(state.channel.rx_frequency == 123);
    REQUIRE(part[2] == 2);
}

TEST_CASE("ID-5100 tuner record keeps an M17 tuner's mode", "[id5100][tuner]")
{
    // The console's mode m17 sets the selected tuner's channel mode: a
    // restart brings it back, the other tuner's FM with it
    memset(part, 0xFF, sizeof(part));
    memset(&state, 0, sizeof(state));
    tunerStore_task(0);
    setTuners();
    state.tuner_mode = VFO;
    state.channel.mode = OPMODE_M17;
    tunerStore_task(0);

    memset(&state, 0, sizeof(state));
    tunerStore_load();
    REQUIRE(state.channel.mode == OPMODE_M17);
    REQUIRE(state.channel.rx_frequency == 145500000);
    REQUIRE(state.vfo_channel.mode == OPMODE_FM);
    REQUIRE(state.alt.channel.mode == OPMODE_FM);
}
