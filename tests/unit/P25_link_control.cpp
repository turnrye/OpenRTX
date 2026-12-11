/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>

#include "protocols/P25/LinkControl.hpp"
#include "protocols/P25/P25Defines.h"
#include "P25_trunk_fixtures.hpp"

using namespace P25;
using namespace P25Fixture;

using Word = std::array<uint8_t, LinkControl::BYTES>;

static Word groupVoice(const uint16_t group, const uint32_t source,
                       const uint8_t options)
{
    Word w = {};
    w[0] = LinkControl::GRP_V_CH_USR;
    w[2] = options;
    w[4] = group >> 8;
    w[5] = group & 0xFF;
    w[6] = (source >> 16) & 0xFF;
    w[7] = (source >> 8) & 0xFF;
    w[8] = source & 0xFF;
    return w;
}

TEST_CASE("P25 link control words of a trunked voice channel",
          "[p25][trunking]")
{
    LinkControl lc;

    SECTION("Group voice channel user")
    {
        Word w = groupVoice(TG_A, UNIT_A, CLEAR);
        REQUIRE(lc.decode(w.data()));
        REQUIRE(lc.kind() == LinkControl::Kind::GROUP_VOICE);
        REQUIRE(lc.target() == TG_A);
        REQUIRE(lc.source() == UNIT_A);
        REQUIRE(lc.options().encrypted == 0);
        REQUIRE(lc.options().priority == 4);

        // Another manufacturer's MFID
        w[1] = 0x90;
        REQUIRE(lc.decode(w.data()) == false);
        REQUIRE(lc.kind() == LinkControl::Kind::NONE);

        // Protected
        w = groupVoice(TG_A, UNIT_A, CLEAR);
        w[0] |= 0x80;
        REQUIRE(lc.decode(w.data()) == false);
    }

    SECTION("Unit to unit voice channel user")
    {
        Word w = {};
        w[0] = LinkControl::UU_V_CH_USR;
        w[2] = ENCRYPTED;
        w[3] = (UNIT_B >> 16) & 0xFF;
        w[4] = (UNIT_B >> 8) & 0xFF;
        w[5] = UNIT_B & 0xFF;
        w[8] = UNIT_A & 0xFF;
        w[7] = (UNIT_A >> 8) & 0xFF;
        REQUIRE(lc.decode(w.data()));
        REQUIRE(lc.kind() == LinkControl::Kind::UNIT_VOICE);
        REQUIRE(lc.target() == UNIT_B);
        REQUIRE(lc.source() == UNIT_A);
        REQUIRE(lc.options().encrypted == 1);
    }

    SECTION("Group voice channel updates")
    {
        Word w = { LinkControl::GRP_V_CH_UPDT,
                   VC_A >> 8,
                   VC_A & 0xFF,
                   0,
                   TG_A,
                   VC_B >> 8,
                   VC_B & 0xFF,
                   0,
                   TG_B & 0xFF };
        REQUIRE(lc.decode(w.data()));
        REQUIRE(lc.kind() == LinkControl::Kind::GROUP_UPDATE);
        REQUIRE(lc.update().count == 2);
        REQUIRE(lc.update().channel[0] == VC_A);
        REQUIRE(lc.update().group[0] == TG_A);
        REQUIRE(lc.update().channel[1] == VC_B);
        REQUIRE(lc.update().group[1] == TG_B);

        Word e = { LinkControl::GRP_V_CH_UPDT_EXP,
                   ENCRYPTED,
                   0,
                   TG_B & 0xFF,
                   VC_B >> 8,
                   VC_B & 0xFF,
                   0,
                   0,
                   0 };
        REQUIRE(lc.decode(e.data()));
        REQUIRE(lc.update().count == 1);
        REQUIRE(lc.update().group[0] == TG_B);
        REQUIRE(lc.update().channel[0] == VC_B);
        REQUIRE(lc.update().explicitOptions);
        REQUIRE(lc.update().options.encrypted == 1);
    }

    SECTION("Call termination")
    {
        Word w = { LinkControl::CALL_TERM, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF };
        REQUIRE(lc.decode(w.data()));
        REQUIRE(lc.kind() == LinkControl::Kind::CALL_TERMINATION);
        REQUIRE(lc.target() == 0xFFFFFF);
    }
}

TEST_CASE("P25 TDULC link control round trips through its FEC",
          "[p25][trunking]")
{
    const Word w = groupVoice(TG_B, UNIT_B, CLEAR);
    uint8_t unit[P25_TERMLC_FRAME_LENGTH_BYTES] = {};
    LinkControl::toTdulc(w.data(), unit);

    Word out = {};
    REQUIRE(LinkControl::fromTdulc(unit, out.data()));
    REQUIRE(out == w);

    // Errors spread over the codewords are corrected
    for (unsigned bit = 120; bit < 400; bit += 23)
        unit[bit / 8] ^= 0x80 >> (bit % 8);
    out.fill(0);
    REQUIRE(LinkControl::fromTdulc(unit, out.data()));
    REQUIRE(out == w);

    LinkControl lc;
    REQUIRE(lc.decode(out.data()));
    REQUIRE(lc.target() == TG_B);
    REQUIRE(lc.source() == UNIT_B);
}
