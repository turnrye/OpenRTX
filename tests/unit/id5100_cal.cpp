/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include "Id5100Cal.hpp"

using namespace id5100;

// The values and worked results quoted in the icom-id5100 analysis,
// firmware-maps calibration.md sections 2 and 7 (the bench radio)
static constexpr uint8_t TEMP_NEUTRAL = 123; // E2: every temperature term 0
static constexpr uint32_t MHZ = 1000000;

static void put32(Calibration &c, uint16_t off, uint32_t v)
{
    c.raw[off] = static_cast<uint8_t>(v >> 24);
    c.raw[off + 1] = static_cast<uint8_t>(v >> 16);
    c.raw[off + 2] = static_cast<uint8_t>(v >> 8);
    c.raw[off + 3] = static_cast<uint8_t>(v);
}

static void put3(Calibration &c, uint16_t off, uint8_t a, uint8_t b, uint8_t d)
{
    c.raw[off] = a;
    c.raw[off + 1] = b;
    c.raw[off + 2] = d;
}

static Calibration benchBlock()
{
    Calibration c;
    std::memset(c.raw, 0, sizeof(c.raw));
    c.valid = true;

    // APC: VHF High 130/131 at 144.0/146.0, Mid 75/76 and Low 48/48 at
    // 144.0/148.0; UHF 150/157, 80/83, 44/46 at 430.0/450.0
    const uint8_t apc[12] = {
        130, 131, 75, 76, 48, 48, 150, 157, 80, 83, 44, 46
    };
    std::memcpy(&c.raw[0x002], apc, sizeof(apc));
    const uint32_t apcHz[12] = { 144000000, 146000000, 144000000, 148000000,
                                 144000000, 148000000, 430000000, 450000000,
                                 430000000, 450000000, 430000000, 450000000 };
    for (int i = 0; i < 12; i++)
        put32(c, 0x010 + 4 * i, apcHz[i]);

    // FMS (reg 6) and FMB (reg 7): L C H, FM then FM-N, VHF then UHF
    put3(c, 0x040, 150, 142, 136);
    put3(c, 0x043, 75, 71, 68);
    put3(c, 0x046, 155, 143, 132);
    put3(c, 0x049, 78, 72, 66);
    put3(c, 0x07C, 141, 146, 151);
    put3(c, 0x07F, 131, 138, 140);
    put3(c, 0x082, 109, 116, 123);
    put3(c, 0x085, 108, 115, 122);
    const uint32_t vhf[3] = { 144100000, 146100000, 147900000 };
    const uint32_t uhf[3] = { 430100000, 440100000, 449900000 };
    for (uint16_t base : { 0x04C, 0x088 }) {
        for (int set = 0; set < 2; set++) {
            for (int k = 0; k < 3; k++) {
                put32(c, base + 12 * set + 4 * k, vhf[k]);
                put32(c, base + 24 + 12 * set + 4 * k, uhf[k]);
            }
        }
    }

    // S-meter, band A, segments 1 and 3
    put3(c, 0x198 + 3, 81, 96, 119);
    put3(c, 0x198 + 9, 84, 100, 122);

    // IDET, APC band edges, the temperature curves' x points, and band A
    // segment 1 of the S-meter curve
    c.raw[0x1CA] = 139;
    c.raw[0x1CB] = 156;
    put32(c, 0x1D8, 140000000);
    put32(c, 0x1DC, 150000000);
    put32(c, 0x1E0, 420000000);
    put32(c, 0x1E4, 450000000);
    put3(c, 0x1F2, 37, 123, 202);

    return c;
}

TEST_CASE("ID-5100 FM deviation and balance follow the frequency and width",
          "[id5100][cal]")
{
    const Calibration c = benchBlock();

    REQUIRE(c.modulation(6, 144000000, false, TEMP_NEUTRAL) == 150);
    REQUIRE(c.modulation(6, 146520000, false, TEMP_NEUTRAL) == 141);
    REQUIRE(c.modulation(6, 148000000, false, TEMP_NEUTRAL) == 136);
    REQUIRE(c.modulation(6, 146520000, true, TEMP_NEUTRAL) == 71);
    REQUIRE(c.modulation(6, 430000000, false, TEMP_NEUTRAL) == 155);
    REQUIRE(c.modulation(6, 430000000, true, TEMP_NEUTRAL) == 78);
    REQUIRE(c.modulation(6, 440 * MHZ, false, TEMP_NEUTRAL) == 144);
    REQUIRE(c.modulation(6, 446 * MHZ, false, TEMP_NEUTRAL) == 137);
    REQUIRE(c.modulation(6, 446 * MHZ, true, TEMP_NEUTRAL) == 69);

    REQUIRE(c.modulation(7, 146520000, false, TEMP_NEUTRAL) == 147);
    REQUIRE(c.modulation(7, 146520000, true, TEMP_NEUTRAL) == 138);
    REQUIRE(c.modulation(7, 446 * MHZ, false, TEMP_NEUTRAL) == 120);
    REQUIRE(c.modulation(7, 446 * MHZ, true, TEMP_NEUTRAL) == 119);
}

TEST_CASE("ID-5100 DV deviation and balance follow the frequency",
          "[id5100][cal]")
{
    // The bench radio's DV bytes (cal 0x0B8 MDS, 0x0D8 MDB: L C H, VHF then
    // UHF; their frequencies at 0x0C0 / 0x0E0, 12 bytes per band), read from
    // its EEPROM backup with the layout of stock FUN_fff663cd / fff6660d's
    // DV branches, and the results worked by hand with FUN_fff6684e's line
    Calibration c = benchBlock();
    put3(c, 0x0B8, 100, 95, 92);
    put3(c, 0x0BB, 101, 93, 86);
    put3(c, 0x0D8, 134, 140, 140);
    put3(c, 0x0DB, 106, 121, 120);
    const uint32_t vhf[3] = { 144100000, 146100000, 147900000 };
    const uint32_t uhf[3] = { 430100000, 440100000, 449900000 };
    for (uint16_t base : { 0x0C0, 0x0E0 }) {
        for (int k = 0; k < 3; k++) {
            put32(c, base + 4 * k, vhf[k]);
            put32(c, base + 12 + 4 * k, uhf[k]);
        }
    }

    // 146.520: upper segment, (420000 >> 8) * -3 / (1800000 >> 8) = 0
    REQUIRE(c.dvModulation(6, 146520000, TEMP_NEUTRAL) == 95);
    REQUIRE(c.dvModulation(7, 146520000, TEMP_NEUTRAL) == 140);
    // 446.000: (5900000 >> 8) * -7 / (9800000 >> 8) = -4, truncated
    REQUIRE(c.dvModulation(6, 446 * MHZ, TEMP_NEUTRAL) == 89);
    REQUIRE(c.dvModulation(7, 446 * MHZ, TEMP_NEUTRAL) == 121);
    // On the points, and extrapolated below the lowest (stock clamps
    // nothing): 420 MHz is 10.1 MHz under 430.1
    REQUIRE(c.dvModulation(6, 144100000, TEMP_NEUTRAL) == 100);
    REQUIRE(c.dvModulation(6, 440100000, TEMP_NEUTRAL) == 93);
    REQUIRE(c.dvModulation(6, 420 * MHZ, TEMP_NEUTRAL) == 109);
    // DV has no narrow set and leaves FM's alone
    REQUIRE(c.modulation(6, 146520000, false, TEMP_NEUTRAL) == 141);

    Calibration blank;
    std::memset(blank.raw, 0, sizeof(blank.raw));
    blank.valid = false;
    REQUIRE(blank.dvModulation(6, 146520000, TEMP_NEUTRAL) == 0);
}

TEST_CASE("ID-5100 TX power follows the frequency, level and temperature",
          "[id5100][cal]")
{
    const Calibration c = benchBlock();

    // High / Mid / Low
    REQUIRE(c.apc(144 * MHZ, 0, TEMP_NEUTRAL) == 130);
    REQUIRE(c.apc(146520000, 0, TEMP_NEUTRAL) == 131);
    REQUIRE(c.apc(146520000, 1, TEMP_NEUTRAL) == 75);
    REQUIRE(c.apc(146520000, 2, TEMP_NEUTRAL) == 48);
    REQUIRE(c.apc(148 * MHZ, 1, TEMP_NEUTRAL) == 76);
    REQUIRE(c.apc(440 * MHZ, 0, TEMP_NEUTRAL) == 153);
    REQUIRE(c.apc(446 * MHZ, 0, TEMP_NEUTRAL) == 155);
    REQUIRE(c.apc(446 * MHZ, 1, TEMP_NEUTRAL) == 82);
    REQUIRE(c.apc(446 * MHZ, 2, TEMP_NEUTRAL) == 45);

    // -10 C (TEMP 30) and 15 C (TEMP 90)
    REQUIRE(c.apc(146520000, 0, 30) == 127);
    REQUIRE(c.apc(446 * MHZ, 0, 30) == 147);
    REQUIRE(c.apc(446 * MHZ, 2, 30) == 37);
    REQUIRE(c.apc(446 * MHZ, 0, 90) == 153);

    REQUIRE(c.idetLimit(146520000) == 139);
    REQUIRE(c.idetLimit(446 * MHZ) == 156);
}

TEST_CASE("ID-5100 RSSI meets the service manual's S-meter anchors",
          "[id5100][cal]")
{
    const Calibration c = benchBlock();

    REQUIRE(c.rssiDbm(Band::A, 146520000, 81) == -113);
    REQUIRE(c.rssiDbm(Band::A, 146520000, 96) == -107);
    REQUIRE(c.rssiDbm(Band::A, 146520000, 119) == -97);
    REQUIRE(c.rssiDbm(Band::A, 446 * MHZ, 84) == -113);
    REQUIRE(c.rssiDbm(Band::A, 446 * MHZ, 122) == -97);
    REQUIRE(c.rssiDbm(Band::A, 146520000, 0) == -127);

    // The bench radio's noise with no signal, AN13 about 41: the lowest
    // squelch level (-127 dBm) opens on it
    REQUIRE(c.rssiDbm(Band::A, 146520000, 41) == -120);
}

TEST_CASE("ID-5100 segments end at 174 and 450 MHz inclusive", "[id5100][cal]")
{
    REQUIRE(calSegment(136 * MHZ) == 0);
    REQUIRE(calSegment(146520000) == 1);
    REQUIRE(calSegment(174 * MHZ) == 1);
    REQUIRE(calSegment(174 * MHZ + 1) == 2);
    REQUIRE(calSegment(450 * MHZ) == 3);
    REQUIRE(calSegment(450 * MHZ + 1) == 4);
}

TEST_CASE("ID-5100 calibration needs stock's signature", "[id5100][cal]")
{
    const char ok[] = "DX3484 V0.20    ";
    const char bad[] = "DX3484 V0.21    ";

    REQUIRE(Calibration::signatureOk(reinterpret_cast<const uint8_t *>(ok)));
    REQUIRE_FALSE(
        Calibration::signatureOk(reinterpret_cast<const uint8_t *>(bad)));

    Calibration blank;
    blank.valid = false;
    REQUIRE(blank.modulation(6, 146520000, false, TEMP_NEUTRAL) == 0);
    REQUIRE(blank.apc(146520000, 0, TEMP_NEUTRAL) == 0);
}
