/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <vector>

#include "platform/targets/ID5100_main/dsp_fsk.h"

// The link under dsp_fsk.c: every frame it sends is kept, and a DSP that
// answers OP_FSK_INFO can be switched on
namespace
{
std::vector<std::vector<uint8_t>> sent;
bool dspAnswers = true;
bool borrowed;
long long now;

void stateReply(uint8_t feature, uint16_t loaded, uint16_t crc)
{
    uint8_t p[FS_LEN] = {};
    p[FS_FEATURE] = feature;
    p[FS_LOADED] = static_cast<uint8_t>(loaded);
    p[FS_LOADED + 1] = static_cast<uint8_t>(loaded >> 8);
    p[FS_CRC] = static_cast<uint8_t>(crc);
    p[FS_CRC + 1] = static_cast<uint8_t>(crc >> 8);
    p[FS_CAPACITY + 1] = 0x40; // 16384
    dspFsk_rxIsr(OP_FSK_STATE, p, FS_LEN);
}
} // namespace

extern "C" {
int dspHost_ortxSend(const uint8_t *frame, uint8_t len)
{
    sent.emplace_back(frame, frame + len);
    if ((frame[1] == OP_FSK_INFO) && dspAnswers)
        stateReply(1, 0, 0xFFFF);
    return 0;
}
int dspHost_ortxParam(uint8_t param, uint16_t value)
{
    const uint8_t f[] = { 0x05,
                          0x61,
                          param,
                          static_cast<uint8_t>(value),
                          static_cast<uint8_t>(value >> 8),
                          0xFF };
    sent.emplace_back(f, f + sizeof(f));
    return 0;
}
int dspHost_borrow(uint8_t mode)
{
    const uint8_t f[] = { 0x03, 0x60, mode, 0xFF };
    sent.emplace_back(f, f + sizeof(f));
    borrowed = true;
    return 0;
}
void dspHost_giveBack(void)
{
    borrowed = false;
}
void dspHost_pump(void)
{
}
long long getTick()
{
    return now;
}
void sleepFor(unsigned int s, unsigned int ms)
{
    now += s * 1000 + ms;
}
}

TEST_CASE("DSP FSK: a symbol period in 1/48000 s, Q16", "[id5100]")
{
    uint16_t whole, frac;
    REQUIRE(dspFsk_period(500000, &whole, &frac)); // MSK144: 24 samples
    REQUIRE(whole == 24);
    REQUIRE(frac == 0);
    REQUIRE(dspFsk_period(104167, &whole, &frac)); // 9600 bd: 5.000016
    REQUIRE(whole == 5);
    REQUIRE(frac < 4);
    REQUIRE(dspFsk_period(2267574, &whole, &frac)); // FSK441: 108.8436
    REQUIRE(whole == 108);
    REQUIRE(frac > 55270);
    REQUIRE(frac < 55300);
    REQUIRE(dspFsk_period(1365312500, &whole, &frac)); // just under 65536
    REQUIRE(!dspFsk_period(1365333334, &whole, &frac));
    REQUIRE(!dspFsk_period(20000, &whole, &frac));     // under one sample
}

TEST_CASE("DSP FSK: OP_FSK_LOAD frames", "[id5100]")
{
    uint8_t f[6 + DSPFSK_LOAD_MAX / 2 + 1];
    const uint8_t packed[] = { 0x01, 0x23, 0x40 };
    const size_t n = dspFsk_buildLoad(f, 2, packed, 5);
    REQUIRE(n == 10);
    const uint8_t want[] = { 0x09, 0x92, 0x02, 0x00, 0x05,
                             0x00, 0x01, 0x23, 0x40, 0xFF };
    REQUIRE(std::memcmp(f, want, n) == 0);
    REQUIRE(f[0] == n - 1); // LEN counts OP .. 0xFF

    // The largest fits the link's LEN, an odd offset or a larger count not
    REQUIRE(dspFsk_buildLoad(f, 0, packed, DSPFSK_LOAD_MAX) == 255);
    REQUIRE(dspFsk_buildLoad(f, 1, packed, 2) == 0);
    REQUIRE(dspFsk_buildLoad(f, 0, packed, DSPFSK_LOAD_MAX + 1) == 0);
    // The clear: offset 0, count 0
    REQUIRE(dspFsk_buildLoad(f, 0, nullptr, 0) == 7);
}

TEST_CASE("DSP FSK: the table's CRC is CRC-16/CCITT-FALSE", "[id5100]")
{
    uint16_t crc = 0xFFFF;
    for (const char *p = "123456789"; *p; p++)
        crc = dspFsk_crcByte(crc, static_cast<uint8_t>(*p));
    REQUIRE(crc == 0x29B1);
}

TEST_CASE("DSP FSK: OP_FSK_STATE parsing", "[id5100]")
{
    uint8_t p[FS_LEN];
    for (unsigned i = 0; i < FS_LEN; i++)
        p[i] = static_cast<uint8_t>(i + 1);
    struct dspFskState st;
    REQUIRE(!dspFsk_parseState(p, FS_LEN - 1, &st));
    REQUIRE(dspFsk_parseState(p, FS_LEN, &st));
    REQUIRE(st.feature == 1);
    REQUIRE(st.state == 2);
    REQUIRE(st.reason == 3);
    REQUIRE(st.played == 0x08070605u);
    REQUIRE(st.loaded == 0x0A09);
    REQUIRE(st.crc == 0x0C0B);
    REQUIRE(st.underruns == 0x1817);
}

TEST_CASE("DSP FSK: setup sends the parameters, then the mode, then a clear",
          "[id5100]")
{
    sent.clear();
    REQUIRE(dspFsk_txSetup(500000, 100000, 900, 31000, false) == 0);
    REQUIRE(borrowed);
    REQUIRE(sent.size() == 8);
    const uint8_t params[] = { 60, 61, 62, 63, 64, 68 };
    for (size_t i = 0; i < 6; i++) {
        REQUIRE(sent[i][1] == 0x61);
        REQUIRE(sent[i][2] == params[i]);
    }
    REQUIRE(sent[1][3] == 24);          // the period, 24 x 1/48000 s
    REQUIRE(sent[3][3] == 5);           // the ramp, 100 us = 4.8 -> 5
    REQUIRE(sent[4][3] == 0x84);        // tau 900 ms
    REQUIRE(sent[6][1] == 0x60);        // the mode, after every parameter
    REQUIRE(sent[6][2] == MODE_FSK_TX);
    REQUIRE(sent[7][1] == OP_FSK_LOAD); // the empty table
    REQUIRE(sent[7][4] == 0);

    // A ramp longer than a sample count fits, a period under a sample not
    REQUIRE(dspFsk_txSetup(20000, 0, 0, 1000, false) == -EINVAL);
    dspFsk_release();
    REQUIRE(!borrowed);
}

TEST_CASE("DSP FSK: info waits for the reply, or says there is none",
          "[id5100]")
{
    struct dspFskState st;
    dspAnswers = true;
    REQUIRE(dspFsk_info(&st, 100) == 0);
    REQUIRE(st.feature == 1);
    REQUIRE(st.capacity == 16384);
    dspAnswers = false;
    REQUIRE(dspFsk_info(&st, 100) == -ENOTSUP);
    dspAnswers = true;
}

TEST_CASE("DSP FSK: levels and go frames", "[id5100]")
{
    sent.clear();
    const int16_t lv[] = { 0, 4000, -4000 };
    REQUIRE(dspFsk_levels(lv, 3) == 0);
    const uint8_t want[] = { 0x09, 0x91, 0x03, 0x00, 0x00,
                             0xA0, 0x0F, 0x60, 0xF0, 0xFF };
    REQUIRE(sent[0] == std::vector<uint8_t>(want, want + sizeof(want)));
    REQUIRE(dspFsk_levels(lv, 0) == -EINVAL);
    REQUIRE(dspFsk_levels(lv, 129) == -EINVAL); // 17-128: feature 2

    REQUIRE(dspFsk_go(144, 208) == 0);
    const uint8_t go[] = { 0x07, 0x93, 0x00, 144, 0, 208, 0, 0xFF };
    REQUIRE(sent[1] == std::vector<uint8_t>(go, go + sizeof(go)));
    REQUIRE(dspFsk_stop() == 0);
    REQUIRE(sent[2][2] == FSK_GO_STOP);
}

TEST_CASE("DSP FSK: the narrow stream, its gaps and NAKs", "[id5100]")
{
    REQUIRE(dspFsk_rxStart(1, 48, false) == 0);
    uint8_t f[4 + 2 * 3] = { 1, 7, 0, 3, 0x10, 0x00, 0xFF, 0xFF, 0x00, 0x80 };
    dspFsk_rxIsr(OP_FSK_RX, f, sizeof(f));
    f[1] = 9; // seq 7 -> 9: one frame lost
    dspFsk_rxIsr(OP_FSK_RX, f, sizeof(f));
    f[0] = 0; // the other band: not ours
    dspFsk_rxIsr(OP_FSK_RX, f, sizeof(f));
    int16_t out[16];
    uint16_t gaps = 0;
    REQUIRE(dspFsk_rxRead(out, 16, &gaps) == 6);
    REQUIRE(out[0] == 16);
    REQUIRE(out[1] == -1);
    REQUIRE(out[2] == -32768);
    REQUIRE(gaps == 1);

    const uint16_t naks = dspFsk_naks(nullptr);
    const uint8_t other[] = { 0x62, 4 };
    dspFsk_rxIsr(0x7F, other, 2);
    REQUIRE(dspFsk_naks(nullptr) == naks); // M17's, not ours
    const uint8_t ours[] = { OP_FSK_GO, 4 };
    uint8_t reason = 0;
    dspFsk_rxIsr(0x7F, ours, 2);
    REQUIRE(dspFsk_naks(&reason) == naks + 1);
    REQUIRE(reason == 4);
    dspFsk_release();
}

TEST_CASE("DSP FSK feature 2: 8-bit symbols, levels in chunks, a long ceiling",
          "[id5100]")
{
    uint8_t f[7 + DSPFSK_LOAD8_MAX];
    const uint8_t syms[] = { 0, 64, 127 };
    REQUIRE(dspFsk_buildLoad8(f, 85, syms, 3) == 10);
    const uint8_t want[] = { 0x09, 0x97, 85, 0, 3, 0, 0, 64, 127, 0xFF };
    REQUIRE(std::memcmp(f, want, sizeof(want)) == 0);
    const uint8_t bad[] = { 128 };
    REQUIRE(dspFsk_buildLoad8(f, 0, bad, 1) == 0);
    REQUIRE(dspFsk_buildLoad8(f, 0, syms, DSPFSK_LOAD8_MAX + 1) == 0);

    // 65 levels: OP_FSK_LEVELS_AT from level 0 (it sets the count); 16 or
    // fewer still go as feature 1's OP_FSK_LEVELS
    int16_t lv[130];
    for (int i = 0; i < 130; i++)
        lv[i] = static_cast<int16_t>(100 * i - 6000);
    sent.clear();
    REQUIRE(dspFsk_levels(lv, 65) == 0);
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0][1] == OP_FSK_LEVELS_AT);
    REQUIRE(sent[0][2] == 0);
    REQUIRE(sent[0][3] == 65);
    REQUIRE(sent[0][0] == 4 + 2 * 65); // OP, first, n, levels, 0xFF
    REQUIRE(sent[0].size() == 5u + 2u * 65u);
    REQUIRE(sent[0][4 + 2 * 64] == static_cast<uint8_t>(lv[64] & 0xFF));
    sent.clear();
    REQUIRE(dspFsk_levels(lv, 128) == 0);
    REQUIRE(sent.size() == 2); // 120, then 8 from level 120
    REQUIRE(sent[1][2] == 120);
    REQUIRE(sent[1][3] == 8);
    REQUIRE(dspFsk_levels(lv, 129) == -EINVAL);
    sent.clear();
    REQUIRE(dspFsk_levels(lv, 16) == 0);
    REQUIRE(sent[0][1] == OP_FSK_LEVELS);

    // Feature 2: the high half always, before the low (a 121 s ceiling,
    // then a 31 s one clears it); feature 1: never, and 65.5 s at most
    sent.clear();
    REQUIRE(dspFsk_txSetup(682666667, 50000000, 312, 121000, true) == 0);
    REQUIRE(sent[0][2] == PARAM_FSK_MAX_MS_HI);
    REQUIRE(sent[0][3] == (121000 >> 16));
    REQUIRE(sent[6][2] == PARAM_FSK_MAX_MS);
    REQUIRE((sent[6][3] | (sent[6][4] << 8)) == (121000 & 0xFFFF));
    dspFsk_release();
    sent.clear();
    REQUIRE(dspFsk_txSetup(500000, 0, 0, 31000, true) == 0);
    REQUIRE(sent[0][2] == PARAM_FSK_MAX_MS_HI);
    REQUIRE(sent[0][3] == 0);
    dspFsk_release();
    sent.clear();
    REQUIRE(dspFsk_txSetup(500000, 0, 0, 31000, false) == 0);
    for (const auto &f : sent)
        REQUIRE(!((f[1] == 0x61) && (f[2] == PARAM_FSK_MAX_MS_HI)));
    REQUIRE(dspFsk_txSetup(500000, 0, 0, 121000, false) == -EINVAL);
    dspFsk_release();
}
