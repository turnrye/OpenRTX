/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>

#include "protocols/P25/Tsbk.hpp"

using namespace P25;

/*
 * Every fixture is synthetic, with made-up identities: WACN $ABCDE, system
 * $123, talkgroups 100 and 200, units 1001 and 1002, channels of identifier
 * 1 on a 440 MHz base.
 */
static constexpr uint32_t WACN = 0xABCDE;
static constexpr uint16_t SYS_ID = 0x123;
static constexpr uint16_t GROUP_A = 100;
static constexpr uint16_t GROUP_B = 200;
static constexpr uint32_t UNIT_A = 1001;
static constexpr uint32_t UNIT_B = 1002;
static constexpr uint16_t CHANNEL_A = 0x1010;
static constexpr uint16_t CHANNEL_B = 0x1020;

using Block = std::array<uint8_t, 12>;

/**
 * Start a block: last block flag set, the opcode and the MFID.
 */
static Block block(const uint8_t opcode, const uint8_t mfid = 0x00)
{
    Block b = {};
    b[0] = 0x80 | opcode;
    b[1] = mfid;
    return b;
}

static void put16(Block &b, const size_t at, const uint32_t v)
{
    b[at] = (v >> 8) & 0xFF;
    b[at + 1] = v & 0xFF;
}

static void put24(Block &b, const size_t at, const uint32_t v)
{
    b[at] = (v >> 16) & 0xFF;
    put16(b, at + 1, v);
}

static void put32(Block &b, const size_t at, const uint32_t v)
{
    put16(b, at, v >> 16);
    put16(b, at + 2, v);
}

TEST_CASE("P25 TSBK group voice grant", "[p25][tsbk]")
{
    Block b = block(Tsbk::GRP_V_CH_GRANT);
    b[2] = 0xC5; // emergency, encrypted, priority 5
    put16(b, 3, CHANNEL_A);
    put16(b, 5, GROUP_A);
    put24(b, 7, UNIT_A);

    Tsbk t;
    REQUIRE(t.decode(b.data()));
    REQUIRE(t.kind() == Tsbk::Kind::GROUP_GRANT);
    REQUIRE(t.grant().channel == CHANNEL_A);
    REQUIRE(t.grant().target == GROUP_A);
    REQUIRE(t.grant().source == UNIT_A);
    REQUIRE(t.grant().options.emergency == 1);
    REQUIRE(t.grant().options.encrypted == 1);
    REQUIRE(t.grant().options.priority == 5);
    REQUIRE(t.grant().update == false);

    b[2] = 0x04; // clear, priority 4
    REQUIRE(t.decode(b.data()));
    REQUIRE(t.grant().options.emergency == 0);
    REQUIRE(t.grant().options.encrypted == 0);
    REQUIRE(t.grant().options.priority == 4);
}

TEST_CASE("P25 TSBK group voice grant updates", "[p25][tsbk]")
{
    Tsbk t;

    SECTION("Two calls")
    {
        Block b = block(Tsbk::GRP_V_CH_GRANT_UPDT);
        put16(b, 2, CHANNEL_A);
        put16(b, 4, GROUP_A);
        put16(b, 6, CHANNEL_B);
        put16(b, 8, GROUP_B);
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.kind() == Tsbk::Kind::GROUP_UPDATE);
        REQUIRE(t.update().count == 2);
        REQUIRE(t.update().channel[0] == CHANNEL_A);
        REQUIRE(t.update().group[0] == GROUP_A);
        REQUIRE(t.update().channel[1] == CHANNEL_B);
        REQUIRE(t.update().group[1] == GROUP_B);
        REQUIRE(t.update().explicitOptions == false);
    }

    SECTION("One call sent twice")
    {
        Block b = block(Tsbk::GRP_V_CH_GRANT_UPDT);
        put16(b, 2, CHANNEL_A);
        put16(b, 4, GROUP_A);
        put16(b, 6, CHANNEL_A);
        put16(b, 8, GROUP_A);
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.update().count == 1);
    }

    SECTION("Explicit")
    {
        Block b = block(Tsbk::GRP_V_CH_GRANT_UPDT_EXP);
        b[2] = 0x43; // encrypted, priority 3
        put16(b, 4, CHANNEL_B);
        put16(b, 6, CHANNEL_B + 1);
        put16(b, 8, GROUP_B);
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.kind() == Tsbk::Kind::GROUP_UPDATE);
        REQUIRE(t.update().count == 1);
        REQUIRE(t.update().channel[0] == CHANNEL_B);
        REQUIRE(t.update().group[0] == GROUP_B);
        REQUIRE(t.update().explicitOptions);
        REQUIRE(t.update().options.encrypted == 1);
        REQUIRE(t.update().options.priority == 3);
    }
}

TEST_CASE("P25 TSBK unit to unit grants", "[p25][tsbk]")
{
    Tsbk t;
    for (const uint8_t op : { Tsbk::UU_V_CH_GRANT, Tsbk::UU_V_CH_GRANT_UPDT }) {
        Block b = block(op);
        put16(b, 2, CHANNEL_B);
        put24(b, 4, UNIT_B);
        put24(b, 7, UNIT_A);
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.kind() == Tsbk::Kind::UNIT_GRANT);
        REQUIRE(t.grant().channel == CHANNEL_B);
        REQUIRE(t.grant().target == UNIT_B);
        REQUIRE(t.grant().source == UNIT_A);
        REQUIRE(t.grant().update == (op == Tsbk::UU_V_CH_GRANT_UPDT));
    }
}

TEST_CASE("P25 TSBK responses", "[p25][tsbk]")
{
    Tsbk t;
    for (const uint8_t op :
         { Tsbk::ACK_RSP_FNE, Tsbk::QUE_RSP, Tsbk::DENY_RSP }) {
        Block b = block(op);
        b[2] = 0x80 | Tsbk::GRP_V_CH_GRANT; // AIV, service: group voice
        b[3] = 0x2F;
        put24(b, 7, UNIT_B);
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.kind() == Tsbk::Kind::RESPONSE);
        REQUIRE(t.response().opcode == op);
        REQUIRE(t.response().serviceType == Tsbk::GRP_V_CH_GRANT);
        REQUIRE(t.response().target == UNIT_B);
        REQUIRE(t.response().reason == ((op == Tsbk::ACK_RSP_FNE) ? 0 : 0x2F));
    }
}

TEST_CASE("P25 TSBK identifier updates", "[p25][tsbk]")
{
    Tsbk t;

    SECTION("VHF/UHF, positive offset")
    {
        // Identifier 1, 12.5 kHz class, +5 MHz = 800 spacings of 6.25 kHz
        Block b = block(Tsbk::IDEN_UP_VU);
        const uint32_t steps = 800;
        b[2] = (1 << 4) | 0x05;
        b[3] = 0x80 | ((steps >> 6) & 0x7F);
        b[4] = ((steps & 0x3F) << 2) | ((50 >> 8) & 0x03);
        b[5] = 50 & 0xFF; // 50 x 125 Hz = 6.25 kHz
        put32(b, 6, 440000000 / 5);
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.kind() == Tsbk::Kind::IDENTIFIER);
        REQUIRE(t.identifier().iden == 1);
        REQUIRE(t.identifier().base == 440000000);
        REQUIRE(t.identifier().spacing == 6250);
        REQUIRE(t.identifier().txOffset == 5000000);
        REQUIRE(t.identifier().tdma == false);
    }

    SECTION("VHF/UHF, negative offset")
    {
        Block b = block(Tsbk::IDEN_UP_VU);
        const uint32_t steps = 96; // 1.2 MHz in 12.5 kHz steps
        b[2] = (2 << 4) | 0x05;
        b[3] = (steps >> 6) & 0x7F;
        b[4] = ((steps & 0x3F) << 2) | ((100 >> 8) & 0x03);
        b[5] = 100 & 0xFF; // 12.5 kHz
        put32(b, 6, 145000000 / 5);
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.identifier().iden == 2);
        REQUIRE(t.identifier().base == 145000000);
        REQUIRE(t.identifier().spacing == 12500);
        REQUIRE(t.identifier().txOffset == -1200000);
    }

    SECTION("800 MHz style")
    {
        // Identifier 3, 12.5 kHz wide (100 x 125 Hz), -45 MHz = 180 x 250 kHz
        Block b = block(Tsbk::IDEN_UP);
        const uint32_t bw = 100;
        const uint32_t steps = 180;
        b[2] = (3 << 4) | ((bw >> 5) & 0x0F);
        b[3] = ((bw & 0x1F) << 3) | ((steps >> 6) & 0x03);
        b[4] = ((steps & 0x3F) << 2) | ((50 >> 8) & 0x03);
        b[5] = 50 & 0xFF;
        put32(b, 6, 851006250 / 5);
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.identifier().iden == 3);
        REQUIRE(t.identifier().base == 851006250);
        REQUIRE(t.identifier().spacing == 6250);
        REQUIRE(t.identifier().txOffset == -45000000);
        REQUIRE(t.identifier().tdma == false);
    }

    SECTION("TDMA")
    {
        Block b = block(Tsbk::IDEN_UP_TDMA);
        b[2] = (4 << 4) | 0x03;
        b[3] = 0x80;
        b[4] = 0x00;
        b[5] = 100;
        put32(b, 6, 440000000 / 5);
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.identifier().iden == 4);
        REQUIRE(t.identifier().tdma);
        REQUIRE(t.identifier().type == 3);
        REQUIRE(t.identifier().spacing == 12500);
    }
}

TEST_CASE("P25 TSBK site broadcasts", "[p25][tsbk]")
{
    Tsbk t;

    SECTION("Network status")
    {
        Block b = block(Tsbk::NET_STS_BCST);
        b[2] = 0x11;
        put24(b, 3, (WACN << 4) | (SYS_ID >> 8));
        b[6] = SYS_ID & 0xFF;
        put16(b, 7, CHANNEL_A);
        b[9] = 0x60;
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.kind() == Tsbk::Kind::NETWORK_STATUS);
        REQUIRE(t.status().lra == 0x11);
        REQUIRE(t.status().wacn == WACN);
        REQUIRE(t.status().sysId == SYS_ID);
        REQUIRE(t.status().channel == CHANNEL_A);
        REQUIRE(t.status().ssc == 0x60);
    }

    SECTION("RFSS and adjacent status")
    {
        for (const uint8_t op : { Tsbk::RFSS_STS_BCST, Tsbk::ADJ_STS_BCST }) {
            Block b = block(op);
            b[2] = 0x22;
            put16(b, 3, 0x1000 | SYS_ID);
            b[5] = 2;
            b[6] = 7;
            put16(b, 7, CHANNEL_B);
            b[9] = 0x04;
            REQUIRE(t.decode(b.data()));
            REQUIRE(t.kind()
                    == ((op == Tsbk::RFSS_STS_BCST) ? Tsbk::Kind::RFSS_STATUS :
                                                      Tsbk::Kind::ADJACENT));
            REQUIRE(t.status().lra == 0x22);
            REQUIRE(t.status().sysId == SYS_ID);
            REQUIRE(t.status().rfss == 2);
            REQUIRE(t.status().site == 7);
            REQUIRE(t.status().channel == CHANNEL_B);
            REQUIRE(t.status().ssc == 0x04);
        }
    }

    SECTION("Secondary control channels")
    {
        Block b = block(Tsbk::SCCB);
        b[2] = 1;
        b[3] = 3;
        put16(b, 4, CHANNEL_A);
        b[6] = 0x04;
        put16(b, 7, CHANNEL_B);
        b[9] = 0x04;
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.kind() == Tsbk::Kind::SECONDARY_CC);
        REQUIRE(t.secondary().rfss == 1);
        REQUIRE(t.secondary().site == 3);
        REQUIRE(t.secondary().count == 2);
        REQUIRE(t.secondary().channel[0] == CHANNEL_A);
        REQUIRE(t.secondary().channel[1] == CHANNEL_B);

        Block e = block(Tsbk::SCCB_EXP);
        e[2] = 1;
        e[3] = 3;
        put16(e, 4, CHANNEL_B);
        REQUIRE(t.decode(e.data()));
        REQUIRE(t.secondary().count == 1);
        REQUIRE(t.secondary().channel[0] == CHANNEL_B);
    }

    SECTION("Synchronisation, network time")
    {
        // 2026-03-14 15:09:30 UTC (4000 microslots), IST set, local -10
        Block b = block(Tsbk::SYNC_BCST);
        const uint32_t year = 26, month = 3, day = 14, hour = 15, minute = 9;
        const uint32_t slots = 4000;
        b[3] = 0x04;
        b[4] = 0x40 | 0x20 | 10;
        b[5] = (year << 1) | (month >> 3);
        b[6] = ((month & 0x07) << 5) | day;
        b[7] = (hour << 3) | (minute >> 3);
        b[8] = ((minute & 0x07) << 5) | (slots >> 8);
        b[9] = slots & 0xFF;
        REQUIRE(t.decode(b.data()));
        REQUIRE(t.kind() == Tsbk::Kind::SYNC);
        const Tsbk::Sync &s = t.sync();
        REQUIRE(s.valid);
        REQUIRE(s.external);
        REQUIRE(s.offsetValid);
        REQUIRE(s.localOffset == -10);
        REQUIRE(s.year == 2026);
        REQUIRE(s.month == 3);
        REQUIRE(s.day == 14);
        REQUIRE(s.hour == 15);
        REQUIRE(s.minute == 9);
        REQUIRE(s.second == 30);

        Block z = block(Tsbk::SYNC_BCST);
        REQUIRE(t.decode(z.data()));
        REQUIRE(t.sync().valid == false);
    }
}

TEST_CASE("P25 TSBK ignores other manufacturers and protected blocks",
          "[p25][tsbk]")
{
    Tsbk t;

    Block b = block(Tsbk::GRP_V_CH_GRANT, 0x90);
    REQUIRE(t.decode(b.data()) == false);
    REQUIRE(t.kind() == Tsbk::Kind::NONE);

    b = block(Tsbk::GRP_V_CH_GRANT);
    b[0] |= 0x40;
    REQUIRE(t.decode(b.data()) == false);
    REQUIRE(t.kind() == Tsbk::Kind::NONE);

    b = block(Tsbk::GRP_V_CH_GRANT, 0x01);
    REQUIRE(t.decode(b.data()));

    // An opcode not decoded
    b = block(0x16);
    REQUIRE(t.decode(b.data()) == false);
    REQUIRE(t.opcode() == 0x16);
}
