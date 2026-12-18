/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The id5100-dsp firmware's AFSK1200 packet messages (protocol 0.8,
 * docs/protocol.md "AFSK1200 packet (0.8)"): OP_RX_FRAME parts put back
 * together per band, OP_TX_FRAME parts built, and the STS_AFSK status
 * section.
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstring>
#include <vector>

#include "platform/targets/ID5100_main/dsp_afsk.h"
#include "platform/targets/ID5100_main/dsp_m17.h"

static std::vector<uint8_t> rxMsg(uint8_t band, uint8_t flags, uint8_t level,
                                  const uint8_t *data, size_t n)
{
    std::vector<uint8_t> m(RXF_DATA + n);
    m[RXF_BAND] = band;
    m[RXF_FLAGS] = flags;
    m[RXF_LEVEL] = level;
    m[RXF_LEN] = static_cast<uint8_t>(n);
    memcpy(&m[RXF_DATA], data, n);
    return m;
}

static std::vector<uint8_t> pattern(size_t n, uint8_t seed)
{
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; i++)
        v[i] = static_cast<uint8_t>(seed + i * 7);
    return v;
}

TEST_CASE("AFSK RX: a frame in one message", "[id5100][afsk]")
{
    static struct dspAfskRx rx;
    dspAfsk_rxReset(&rx, 0x03);

    const auto f = pattern(40, 1);
    auto m = rxMsg(1, 0, 200, f.data(), f.size());
    REQUIRE(dspAfsk_rxPush(&rx, m.data(), m.size()));

    uint8_t buf[AFSK_MAX_FRAME];
    uint8_t band = 9, level = 0;
    REQUIRE(dspAfsk_rxTake(&rx, buf, sizeof(buf), &band, &level) == 40);
    CHECK(memcmp(buf, f.data(), 40) == 0);
    CHECK(band == 1);
    CHECK(level == 200);
    CHECK(dspAfsk_rxTake(&rx, buf, sizeof(buf), nullptr, nullptr) == 0);
}

TEST_CASE("AFSK RX: a long frame in parts, two bands interleaved",
          "[id5100][afsk]")
{
    static struct dspAfskRx rx;
    dspAfsk_rxReset(&rx, 0x03);

    const auto a = pattern(AFSK_MAX_FRAME, 3);
    const auto b = pattern(60, 5);

    auto a1 = rxMsg(0, RXF_MORE, 180, a.data(), RXF_MAX);
    auto b1 = rxMsg(1, 0, 100, b.data(), b.size());
    auto a2 = rxMsg(0, RXF_CONT, 0, &a[RXF_MAX], a.size() - RXF_MAX);

    CHECK_FALSE(dspAfsk_rxPush(&rx, a1.data(), a1.size()));
    CHECK(dspAfsk_rxPush(&rx, b1.data(), b1.size()));
    CHECK(dspAfsk_rxPush(&rx, a2.data(), a2.size()));

    uint8_t buf[AFSK_MAX_FRAME];
    uint8_t band = 9, level = 0;
    REQUIRE(dspAfsk_rxTake(&rx, buf, sizeof(buf), &band, &level) == 60);
    CHECK(band == 1);
    REQUIRE(dspAfsk_rxTake(&rx, buf, sizeof(buf), &band, &level)
            == AFSK_MAX_FRAME);
    CHECK(band == 0);
    CHECK(level == 180);
    CHECK(memcmp(buf, a.data(), a.size()) == 0);
}

TEST_CASE("AFSK RX: parts out of order and unwanted bands are dropped",
          "[id5100][afsk]")
{
    static struct dspAfskRx rx;
    dspAfsk_rxReset(&rx, 0x01);
    const auto f = pattern(20, 7);
    uint8_t buf[AFSK_MAX_FRAME];

    SECTION("a continuation with no start")
    {
        auto m = rxMsg(0, RXF_CONT, 0, f.data(), f.size());
        CHECK_FALSE(dspAfsk_rxPush(&rx, m.data(), m.size()));
        CHECK(rx.broken == 1);
    }

    SECTION("band B, not asked for")
    {
        auto m = rxMsg(1, 0, 0, f.data(), f.size());
        CHECK_FALSE(dspAfsk_rxPush(&rx, m.data(), m.size()));
    }

    SECTION("a length that does not match the message")
    {
        auto m = rxMsg(0, 0, 0, f.data(), f.size());
        m.pop_back();
        CHECK_FALSE(dspAfsk_rxPush(&rx, m.data(), m.size()));
    }

    CHECK(dspAfsk_rxTake(&rx, buf, sizeof(buf), nullptr, nullptr) == 0);
}

TEST_CASE("AFSK RX: a full queue counts its drops", "[id5100][afsk]")
{
    static struct dspAfskRx rx;
    dspAfsk_rxReset(&rx, 0x01);
    const auto f = pattern(10, 9);
    auto m = rxMsg(0, 0, 0, f.data(), f.size());

    for (unsigned i = 0; i < DSPAFSK_RX_SLOTS - 1; i++)
        REQUIRE(dspAfsk_rxPush(&rx, m.data(), m.size()));
    CHECK_FALSE(dspAfsk_rxPush(&rx, m.data(), m.size()));
    CHECK(rx.drops == 1);

    uint8_t small[4];
    CHECK(dspAfsk_rxTake(&rx, small, sizeof(small), nullptr, nullptr)
          == -EMSGSIZE);
}

TEST_CASE("AFSK TX: a short frame is one OP_TX_FRAME", "[id5100][afsk]")
{
    const auto f = pattern(30, 11);
    uint8_t out[DSPAFSK_TX_MSG_MAX * 2];

    const size_t n = dspAfsk_buildTx(out, sizeof(out), f.data(), f.size(), 30);
    REQUIRE(n == 2 + TXF_DATA + 30 + 1);
    CHECK(out[0] == TXF_DATA + 30 + 2);
    CHECK(out[1] == OP_TX_FRAME);
    CHECK(out[2 + TXF_FLAGS] == 0);
    CHECK(out[2 + TXF_TXDELAY] == 30);
    CHECK(out[2 + TXF_LEN] == 30);
    CHECK(memcmp(&out[2 + TXF_DATA], f.data(), 30) == 0);
    CHECK(out[n - 1] == 0xFF);
    CHECK(dspAfsk_msgLen(out) == n);
}

TEST_CASE("AFSK TX: the longest frame goes in two parts", "[id5100][afsk]")
{
    const auto f = pattern(AFSK_MAX_FRAME, 13);
    uint8_t out[DSPAFSK_TX_MSG_MAX * 2];

    const size_t n = dspAfsk_buildTx(out, sizeof(out), f.data(), f.size(), 0);
    REQUIRE(n > 0);

    const size_t first = dspAfsk_msgLen(out);
    CHECK(out[0] == 0xFE); // the longest LEN the link carries
    CHECK(out[2 + TXF_FLAGS] == TXF_MORE);
    CHECK(out[2 + TXF_LEN] == TXF_MAX);

    const uint8_t *second = &out[first];
    CHECK(second[1] == OP_TX_FRAME);
    CHECK(second[2 + TXF_FLAGS] == TXF_CONT);
    CHECK(second[2 + TXF_TXDELAY] == 0);
    CHECK(second[2 + TXF_LEN] == AFSK_MAX_FRAME - TXF_MAX);
    CHECK(first + dspAfsk_msgLen(second) == n);

    std::vector<uint8_t> back(&out[2 + TXF_DATA], &out[2 + TXF_DATA + TXF_MAX]);
    back.insert(back.end(), &second[2 + TXF_DATA],
                &second[2 + TXF_DATA + AFSK_MAX_FRAME - TXF_MAX]);
    CHECK(back == f);
}

TEST_CASE("AFSK TX: bad lengths and too little room", "[id5100][afsk]")
{
    const auto f = pattern(AFSK_MAX_FRAME + 1, 1);
    uint8_t out[DSPAFSK_TX_MSG_MAX * 2];

    CHECK(dspAfsk_buildTx(out, sizeof(out), f.data(), 0, 0) == 0);
    CHECK(dspAfsk_buildTx(out, sizeof(out), f.data(), f.size(), 0) == 0);
    CHECK(dspAfsk_buildTx(out, 10, f.data(), 30, 0) == 0);
}

TEST_CASE("AFSK status: the STS_AFSK section of a 0.8 status", "[id5100][afsk]")
{
    uint8_t st[ST_LEN] = { 0 };
    st[ST_PROTO] = 0;
    st[ST_PROTO + 1] = 8;
    st[ST_MODE] = MODE_AFSK;
    // The sections 0.7 sends, each empty, then STS_AFSK
    size_t at = ST_SECTIONS;
    const uint8_t empty[] = { STS_PHY, STS_VOC, STS_FSK, STS_LOOP };
    for (uint8_t id : empty) {
        st[at] = id;
        st[at + 1] = 0;
        at += ST_SEC_HDR;
    }
    REQUIRE(at <= ST_AFSK_SEC);
    // A filler section up to where the layout puts STS_AFSK
    if (at < ST_AFSK_SEC) {
        st[at] = 0x7E;
        st[at + 1] = static_cast<uint8_t>(ST_AFSK_SEC - at - ST_SEC_HDR);
    }
    st[ST_AFSK_SEC] = STS_AFSK;
    st[ST_AFSK_SEC + 1] = ST_AFSK_LEN;
    st[ST_AFSK_BANDS] = 0x02;
    st[ST_AFSK_TX] = AFT_DATA;
    st[ST_AFSK_OK + 2] = 7;
    st[ST_AFSK_BAD] = 3;
    st[ST_AFSK_LEVEL + 1] = 190;
    st[ST_AFSK_TWIST + 1] = 0xFA; // -3 dB
    st[ST_AFSK_DCD] = 0x02;
    st[ST_AFSK_TX_END] = TXE_DONE;
    st[ST_AFSK_SENT] = 0x34;
    st[ST_AFSK_SENT + 1] = 0x12;
    st[ST_AFSK_QUEUED] = 1;

    struct dspStatus s;
    REQUIRE(dspM17_parseStatus(st, sizeof(st), &s) == 0);
    REQUIRE(s.hasAfsk);
    CHECK(s.afsk.bands == 0x02);
    CHECK(s.afsk.tx == AFT_DATA);
    CHECK(s.afsk.ok[1] == 7);
    CHECK(s.afsk.bad[0] == 3);
    CHECK(s.afsk.level[1] == 190);
    CHECK(s.afsk.twist[1] == -6);
    CHECK(s.afsk.dcd == 0x02);
    CHECK(s.afsk.txEnd == TXE_DONE);
    CHECK(s.afsk.sent == 0x1234);
    CHECK(s.afsk.queued == 1);
}
