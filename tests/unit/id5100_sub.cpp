/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include "Id5100Sub.hpp"

using namespace id5100;

TEST_CASE("SUB image for 146.520 MHz FM receive", "[id5100]")
{
    uint8_t f[SUB_FRAME_MAX];
    SubRegs s;
    s.setRx(Band::A, 146520000);
    s.setRx(Band::B, 0);
    s.setTx(146520000);
    s.setTrim(0x80, 0x7F);
    s.setAudio(Band::A, true);

    const uint8_t want[] = { 0xFC, 0x00, 0x02, 0x50, 0xCD, 0xD0, 0x02,
                             0xC3, 0x3E, 0xB0, 0x08, 0xBB, 0xB7, 0xC0,
                             0x3B, 0x9A, 0xCA, 0x00, 0x08, 0xBB, 0xB7,
                             0xC0, 0,    0,    0,    0,    0x09, 0x02,
                             0x01, 0x33, 0x80, 0x7F, 0x00, 0xFE };
    size_t n = s.nextFrame(f);
    REQUIRE(n == sizeof(want));
    REQUIRE(std::memcmp(f, want, n) == 0);
    REQUIRE(s.nextFrame(f) == 0);

    SECTION("squelch gate")
    {
        s.setSquelchOpen(Band::A, true);
        n = s.nextFrame(f);
        REQUIRE(n == 4);
        REQUIRE(f[1] == 0x1A);
        REQUIRE(f[2] == 0x09);
        s.setSquelchOpen(Band::A, false);
        n = s.nextFrame(f);
        REQUIRE(n == 4);
        REQUIRE(f[2] == 0x01);
    }

    SECTION("retune sends only the changed bytes")
    {
        s.setRx(Band::A, 145500000); // 08 AC 2B 60
        n = s.nextFrame(f);
        REQUIRE(n == 6);
        REQUIRE(f[1] == 0x09);
        REQUIRE(f[2] == 0xAC);
        REQUIRE(f[4] == 0x60);
    }

    SECTION("UHF uses the low-side LO on band A")
    {
        s.setRx(Band::A, 446000000);
        s.nextFrame(f);
        REQUIRE(s.reg(0x17) == 0x01);
    }

    SECTION("bytes from 0xFB are escaped")
    {
        s.setTrim(0xFC, 0x7F);
        n = s.nextFrame(f);
        REQUIRE(n == 5);
        REQUIRE(f[2] == 0xFF);
        REQUIRE(f[3] == 0x0C);
    }
}

TEST_CASE("Expander words", "[id5100]")
{
    uint8_t e[3];
    expanderWords(146520000, 0, false, false, 0, e);
    REQUIRE((e[0] == 0x03 && e[1] == 0x59 && e[2] == 0x04));
    expanderWords(0, 0, false, false, 146520000, e);
    REQUIRE((e[0] == 0x01 && e[1] == 0x5B && e[2] == 0x04));
}

TEST_CASE("UHF key keeps band B's TX LO mode and VCO table", "[id5100]")
{
    // Receiver A on 430, band B parked: a UHF key transmits on band B
    SubRegs s;
    s.setRx(Band::A, 430187500);
    s.setRx(Band::B, 0);
    s.setTx(430187500);
    s.setTxMode(true);

    // The radio's apply() sets both receivers again before each frame
    s.setRx(Band::A, 430187500);
    s.setRx(Band::B, 0);
    REQUIRE(s.reg(0x17) == 0x11);

    // Unkeyed, the parked band B goes back to its receive mode
    s.setTxMode(false);
    s.setRx(Band::B, 0);
    REQUIRE(s.reg(0x17) == 0x01);

    // Band B kept powered while parked still takes the TX VCO table
    uint8_t e[3];
    expanderWords(430187500, 0, false, false, 430187500, e, true);
    REQUIRE(e[0] == 0x8D);
    REQUIRE(e[2] == 0xE2);
}

TEST_CASE("A forced E byte replaces the table only while receiving", "[id5100]")
{
    uint8_t e[3];

    // 222 MHz is in the gap: the table switches band A's VCOs off
    expanderWords(222000000, 0, false, false, 0, e);
    REQUIRE((e[2] & 0x0E) == 0);

    // Forced to the shifted VHF row (0xB0: VVCOC, VCOSHIFT, VR5C)
    expanderWords(222000000, 0, false, false, 0, e, false, 0xB0);
    REQUIRE((e[2] & 0x0E) == 0x0C); // L_VCOSHIFT, L_VVCOC
    REQUIRE((e[0] & 0x03) == 0x03); // L_VR5C, band A on

    // Band A off: the force does nothing
    expanderWords(0, 0, false, false, 0, e, false, 0xB0);
    REQUIRE((e[2] & 0x0E) == 0);

    // While transmitting, band A follows the TX table, not the force
    uint8_t tx[3];
    expanderWords(146520000, 0, false, false, 146520000, tx);
    expanderWords(146520000, 0, false, false, 146520000, e, false, 0xFF);
    REQUIRE(std::memcmp(e, tx, 3) == 0);
}

TEST_CASE("The DV path is MAIN_DASEL alone", "[id5100]")
{
    // SUB reg 0x18 b1 (stock FUN_fff647e3); MIC1/MIC2 and every other
    // register stay as they were
    SubRegs s;
    s.setRx(Band::A, 146520000);
    const uint8_t r18 = s.reg(0x18);
    REQUIRE((r18 & 0x02) == 0);
    uint8_t before[SUB_REGS];
    for (size_t i = 0; i < SUB_REGS; i++)
        before[i] = s.reg(i);

    s.setDvPath(true);
    REQUIRE(s.reg(0x18) == (r18 | 0x02));
    for (size_t i = 0; i < SUB_REGS; i++)
        if (i != 0x18)
            REQUIRE(s.reg(i) == before[i]);

    s.setDvPath(false);
    REQUIRE(s.reg(0x18) == r18);
}

TEST_CASE("TX band limits", "[id5100]")
{
    // Stock's wide table: 137-174 and 400-470 MHz, edges included
    REQUIRE(txAllowed(146520000));
    REQUIRE(txAllowed(446000000));
    REQUIRE(txAllowed(137000000));
    REQUIRE(txAllowed(174000000));
    REQUIRE(txAllowed(400000000));
    REQUIRE(txAllowed(470000000));
    REQUIRE_FALSE(txAllowed(136999999));
    REQUIRE_FALSE(txAllowed(174000001));
    REQUIRE_FALSE(txAllowed(222000000));
    REQUIRE_FALSE(txAllowed(399999999));
    REQUIRE_FALSE(txAllowed(470000001));
    REQUIRE_FALSE(txAllowed(121500000));
}

TEST_CASE("Each PLL takes the step whose grid holds its frequency", "[id5100]")
{
    SubRegs s;
    s.setRx(Band::A, 146520000);
    s.setRx(Band::B, 446006250);
    s.setTx(430187500);
    REQUIRE(s.reg(0x14) == 0); // 5 kHz
    REQUIRE(s.reg(0x15) == 1); // 6.25 kHz
    REQUIRE(s.reg(0x16) == 1);

    // 12.5 kHz channels off the 5 kHz grid, and a parked receiver
    s.setRx(Band::A, 145512500);
    s.setRx(Band::B, 0);
    s.setTx(441112500);
    REQUIRE(s.reg(0x14) == 1);
    REQUIRE(s.reg(0x15) == 0);
    REQUIRE(s.reg(0x16) == 1);
}
