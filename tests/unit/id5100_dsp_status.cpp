/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The id5100-dsp status (OP_STATUS) of protocol 0.7, against the table of
 * id5100-dsp docs/protocol.md, "One firmware (0.7)": the offsets below are
 * that table's numbers, written out rather than taken from dsp_proto.h, so
 * a header that drifts from the document fails here.
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstring>
#include <vector>

#include "platform/targets/ID5100_main/dsp_m17.h"
#include "platform/targets/ID5100_main/dsp_proto.h"

namespace
{

void put16(std::vector<uint8_t> &p, size_t at, uint16_t v)
{
    p[at] = v & 0xFF;
    p[at + 1] = v >> 8;
}

void put32(std::vector<uint8_t> &p, size_t at, uint32_t v)
{
    put16(p, at, v & 0xFFFF);
    put16(p, at + 2, v >> 16);
}

// A 0.7 status as the firmware sends it, every field set
std::vector<uint8_t> status07()
{
    std::vector<uint8_t> p(130, 0);
    p[0] = 0; // ST_PROTO: 0.7
    p[1] = 7;
    put16(p, 46, PCMS_ON | PCMS_PLAYING);
    put16(p, 48, 9);
    put32(p, 50, 70000);
    put16(p, 54, 1);
    put16(p, 56, 2);
    put16(p, 58, 3);
    put32(p, 60, 80000);
    put16(p, 64, 4);

    p[66] = 2;        // STS_PHY, 20 bytes
    p[67] = 20;
    p[68] = MODE_P25; // band A
    p[69] = MODE_DSTAR;
    p[70] = MODE_DMR; // heard
    p[71] = MODE_M17;
    p[72] = 7;        // kind
    p[73] = 8;
    p[74] = POL_RX_B;
    p[75] = POL_RX_A | POL_RX_B;
    put16(p, 76, 300);
    put16(p, 78, 301);
    put16(p, 80, 400);
    put16(p, 82, 401);
    put16(p, 84, 500);
    p[86] = MODE_DSTAR;
    p[87] = 6;

    p[88] = 3; // STS_VOC, 26 bytes
    p[89] = 26;
    p[90] = 2;
    p[91] = 1;
    p[92] = VOC_CF_SPEAKER | VOC_CF_CHAN_B;
    p[93] = 1;
    put32(p, 94, 1000);
    put32(p, 98, 2000);
    put32(p, 102, 300000);
    put32(p, 106, 100000);
    put16(p, 110, 50);
    put16(p, 112, 2);
    p[114] = 5;
    p[115] = 255;

    p[116] = 4; // STS_FSK, 12 bytes
    p[117] = 12;
    p[118] = FSK_PLAYING;
    p[119] = FSK_END_MAXTIME;
    put32(p, 120, 123456);
    put16(p, 124, 512);
    put16(p, 126, 3);
    put16(p, 128, 4);
    return p;
}

} // namespace

TEST_CASE("ID-5100 DSP status: the 0.7 layout of protocol.md", "[id5100][dsp]")
{
    // The header's offsets are the document's
    STATIC_REQUIRE(ST_LEN >= 130); // later sections follow
    STATIC_REQUIRE(ST_LEN_0_6V == 66);
    STATIC_REQUIRE(ST_SECTIONS == 66);
    STATIC_REQUIRE((ST_PHY_SEC == 66) && (ST_PHY_LEN == 20));
    STATIC_REQUIRE((ST_VOC_SEC == 88) && (ST_VOC_LEN == 26));
    STATIC_REQUIRE((ST_FSK_SEC == 116) && (ST_FSK_LEN == 12));
    STATIC_REQUIRE((STS_PHY == 2) && (STS_VOC == 3) && (STS_FSK == 4));
    STATIC_REQUIRE((ST_PHY_MODE == 68) && (ST_PHY_DROPS == 84)
                   && (ST_PHY_FLIPS == 87));
    STATIC_REQUIRE((ST_VOC_OVERLAY == 90) && (ST_VOC_TX_FRAMES == 110)
                   && (ST_VOC_SPK_DROPS == 115));
    STATIC_REQUIRE((ST_FSK_STATE == 118) && (ST_FSK_RX_DROPS == 128));
    STATIC_REQUIRE((VOC_CF_SPEAKER == 0x02) && (VOC_CF_MIC == 0x04)
                   && (VOC_CF_CHAN_B == 0x08) && (VOC_CF_TX == 0x10));

    const std::vector<uint8_t> p = status07();
    struct dspStatus st;
    REQUIRE(dspM17_parseStatus(p.data(), p.size(), &st) == 0);
    CHECK(st.minor == 7);
    CHECK(st.pcm);
    CHECK(st.pcmFill == 9);
    CHECK(st.pcmFrames == 70000);
    CHECK(st.pcmGaps == 3);
    CHECK(st.micFrames == 80000);
    CHECK(st.micDrops == 4);

    REQUIRE(st.hasPhy);
    CHECK(st.phy.mode[0] == MODE_P25);
    CHECK(st.phy.mode[1] == MODE_DSTAR);
    CHECK(st.phy.heard[0] == MODE_DMR);
    CHECK(st.phy.heard[1] == MODE_M17);
    CHECK(st.phy.kind[0] == 7);
    CHECK(st.phy.kind[1] == 8);
    CHECK(st.phy.pol == POL_RX_B);
    CHECK(st.phy.polFound == (POL_RX_A | POL_RX_B));
    CHECK(st.phy.locks[0] == 300);
    CHECK(st.phy.locks[1] == 301);
    CHECK(st.phy.detects[0] == 400);
    CHECK(st.phy.detects[1] == 401);
    CHECK(st.phy.drops == 500);
    CHECK(st.phy.txMode == MODE_DSTAR);
    CHECK(st.phy.flips == 6);

    REQUIRE(st.hasVoc);
    CHECK(st.voc.overlay == 2);
    CHECK(st.voc.codec == 1);
    CHECK(st.voc.flags == (VOC_CF_SPEAKER | VOC_CF_CHAN_B));
    CHECK(st.voc.chan == 1);
    CHECK(st.voc.encoded == 1000);
    CHECK(st.voc.decoded == 2000);
    CHECK(st.voc.encMax == 300000);
    CHECK(st.voc.decMax == 100000);
    CHECK(st.voc.txFrames == 50);
    CHECK(st.voc.txDrops == 2);
    CHECK(st.voc.slow == 5);
    CHECK(st.voc.spkDrops == 255);

    REQUIRE(st.hasFsk);
    CHECK(st.fsk.state == FSK_PLAYING);
    CHECK(st.fsk.reason == FSK_END_MAXTIME);
    CHECK(st.fsk.played == 123456);
    CHECK(st.fsk.loaded == 512);
    CHECK(st.fsk.underruns == 3);
    CHECK(st.fsk.rxDrops == 4);
}

TEST_CASE("ID-5100 DSP status: a later firmware's section is skipped",
          "[id5100][dsp]")
{
    // dsp-next-5 appends STS_LOOP (5), ten bytes, which this parser skips
    std::vector<uint8_t> p = status07();
    p.insert(p.end(), { 5, 10, 1, 0, 2, 0, 3, 0, 4, 0, 5, 0 });
    struct dspStatus st;
    REQUIRE(dspM17_parseStatus(p.data(), p.size(), &st) == 0);
    REQUIRE(st.hasPhy);
    REQUIRE(st.hasVoc);
    REQUIRE(st.hasFsk);
    CHECK(st.fsk.rxDrops == 4);
}

TEST_CASE("ID-5100 DSP status: the speaker meter (0.9)", "[id5100][dsp]")
{
    STATIC_REQUIRE((STS_SPK == 8) && (ST_SPK_SEC == 180) && (ST_SPK_LEN == 18));
    STATIC_REQUIRE((ST_SPK_MS == 182) && (ST_SPK_STARTS == 198));
    STATIC_REQUIRE((STS_DAC == 9) && (ST_DAC_SEC == 200) && (ST_DAC_LEN == 8)
                   && (ST_DAC_L == 202) && (ST_DAC_R == 206)
                   && (ST_LEN == 210));

    std::vector<uint8_t> p = status07();
    p[1] = 9;
    p.resize(200, 0);
    p[130] = 9; // a section this parser skips, up to the meter's
    p[131] = 48;
    p[180] = STS_SPK;
    p[181] = 18;
    put32(p, 182, 1311); // -20 dBFS
    put16(p, 186, 4100);
    put16(p, 188, 12);
    put32(p, 190, 600);
    put32(p, 194, 7);
    put16(p, 198, 2);
    p.resize(210, 0);
    p[200] = STS_DAC;
    p[201] = 8;
    put32(p, 202, 131072); // a full-scale sine on the left
    put32(p, 206, 0);
    struct dspStatus st;
    REQUIRE(dspM17_parseStatus(p.data(), p.size(), &st) == 0);
    REQUIRE(st.hasDac);
    CHECK(st.spk.dacL == 131072);
    CHECK(st.spk.dacR == 0);
    REQUIRE(st.hasSpk);
    CHECK(st.spk.ms == 1311);
    CHECK(st.spk.peak == 4100);
    CHECK(st.spk.windows == 12);
    CHECK(st.spk.voc == 600);
    CHECK(st.spk.main == 7);
    CHECK(st.spk.starts == 2);
    REQUIRE(st.hasFsk);
    CHECK(st.fsk.rxDrops == 4);

    // A 0.8 status has no meter
    p.resize(130);
    REQUIRE(dspM17_parseStatus(p.data(), p.size(), &st) == 0);
    CHECK(!st.hasSpk);
    CHECK(!st.hasDac);
    CHECK(st.spk.ms == 0);
}

TEST_CASE("ID-5100 DSP status: a longer status kept by whole sections",
          "[id5100][dsp]")
{
    // A later firmware's meter grown to 26 bytes: a 208-byte status
    std::vector<uint8_t> p = status07();
    p[1] = 9;
    p.resize(208, 0);
    p[130] = 9;
    p[131] = 48;
    p[180] = STS_SPK;
    p[181] = 26;
    put32(p, 182, 1311);
    put32(p, 200, 99);

    CHECK(dspM17_fitStatus(p.data(), p.size(), 240) == 208);
    CHECK(dspM17_fitStatus(p.data(), p.size(), 208) == 208);
    // In 200 bytes the meter does not fit: the sections before it do
    const size_t kept = dspM17_fitStatus(p.data(), p.size(), 200);
    CHECK(kept == 180);
    struct dspStatus st;
    REQUIRE(dspM17_parseStatus(p.data(), kept, &st) == 0);
    CHECK(st.hasFsk);
    CHECK(!st.hasSpk);
    // In more room the grown meter reads, its known fields in place
    REQUIRE(dspM17_parseStatus(p.data(), p.size(), &st) == 0);
    REQUIRE(st.hasSpk);
    CHECK(st.spk.ms == 1311);
    // Shorter than the fixed fields: cut there
    CHECK(dspM17_fitStatus(p.data(), p.size(), 40) == 40);
}

TEST_CASE("ID-5100 DSP status: sections found by id and length",
          "[id5100][dsp]")
{
    struct dspStatus st;

    SECTION("a 0.6 status has no sections")
    {
        std::vector<uint8_t> p = status07();
        p[1] = 6;
        REQUIRE(dspM17_parseStatus(p.data(), 66, &st) == 0);
        CHECK(st.pcm);
        CHECK(!st.hasPhy);
        CHECK(!st.hasVoc);
        CHECK(!st.hasFsk);
        CHECK(st.phy.locks[0] == 0);
    }

    SECTION("sections in another order, one unknown, one longer")
    {
        const std::vector<uint8_t> d = status07();
        std::vector<uint8_t> p(d.begin(), d.begin() + 66);
        // FSK first, then an unknown section 9, then PHY grown by 2 bytes
        p.insert(p.end(), d.begin() + 116, d.end());
        p.insert(p.end(), { 9, 3, 0xAA, 0xBB, 0xCC });
        p.push_back(2);
        p.push_back(22);
        p.insert(p.end(), d.begin() + 68, d.begin() + 88);
        p.insert(p.end(), { 0x11, 0x22 });
        REQUIRE(dspM17_parseStatus(p.data(), p.size(), &st) == 0);
        REQUIRE(st.hasFsk);
        CHECK(st.fsk.played == 123456);
        CHECK(st.fsk.rxDrops == 4);
        REQUIRE(st.hasPhy);
        CHECK(st.phy.drops == 500);
        CHECK(st.phy.flips == 6);
        CHECK(!st.hasVoc);
        CHECK(st.voc.encoded == 0);
    }

    SECTION("a shorter section reads zero past its end")
    {
        std::vector<uint8_t> p = status07();
        p.resize(88 + 2 + 8); // the vocoder's section cut after `encoded`
        p[89] = 8;
        REQUIRE(dspM17_parseStatus(p.data(), p.size(), &st) == 0);
        REQUIRE(st.hasVoc);
        CHECK(st.voc.flags == (VOC_CF_SPEAKER | VOC_CF_CHAN_B));
        CHECK(st.voc.encoded == 1000);
        CHECK(st.voc.decoded == 0);
        CHECK(!st.hasFsk);
    }

    SECTION("a section past the payload's end is refused")
    {
        std::vector<uint8_t> p = status07();
        p[117] = 13;
        CHECK(dspM17_parseStatus(p.data(), p.size(), &st) == -EINVAL);
    }
}
