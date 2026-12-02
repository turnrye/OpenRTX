/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>

#include "protocols/DMR/LinkControl.h"

TEST_CASE("DMR group call link control", "[dmr][lc]")
{
    uint8_t lc[DMR_LC_LENGTH];
    memset(lc, 0xAA, sizeof(lc));

    dmr_buildVoiceLc(lc, true, 91, 3101003);

    const uint8_t expected[DMR_LC_LENGTH] = {
        DMR_FLCO_GROUP, 0x00, 0x00, // Call type, feature set, options
        0x00,           0x00, 0x5B, // Talkgroup 91
        0x2F,           0x51, 0x4B, // Source 3101003
        0x00,           0x00, 0x00  // Error correction, from the chip
    };

    REQUIRE(memcmp(lc, expected, sizeof(lc)) == 0);
}

TEST_CASE("DMR private call link control", "[dmr][lc]")
{
    uint8_t lc[DMR_LC_LENGTH];
    dmr_buildVoiceLc(lc, false, 2357322, 3101003);

    REQUIRE(lc[0] == DMR_FLCO_PRIVATE);
    REQUIRE(lc[3] == 0x23);
    REQUIRE(lc[4] == 0xF8);
    REQUIRE(lc[5] == 0x4A);
}

TEST_CASE("DMR link control addresses are 24 bits", "[dmr][lc]")
{
    uint8_t lc[DMR_LC_LENGTH];

    // The All Call address, the largest there is
    dmr_buildVoiceLc(lc, true, 0xFFFFFF, 0xFFFFFF);
    for (int i = 3; i < 9; i++)
        REQUIRE(lc[i] == 0xFF);

    // Anything above 24 bits does not fit and is cut down
    dmr_buildVoiceLc(lc, true, 0x1000005, 0x2000006);
    REQUIRE(lc[3] == 0x00);
    REQUIRE(lc[5] == 0x05);
    REQUIRE(lc[6] == 0x00);
    REQUIRE(lc[8] == 0x06);
}

TEST_CASE("DMR link control parses back what was built", "[dmr][lc]")
{
    uint8_t lc[DMR_LC_LENGTH];
    struct dmrVoiceCall call;

    dmr_buildVoiceLc(lc, true, 91, 3101003);
    REQUIRE(dmr_parseVoiceLc(lc, &call));
    REQUIRE(call.groupCall);
    REQUIRE(call.dstId == 91);
    REQUIRE(call.srcId == 3101003);
    REQUIRE_FALSE(call.encrypted);

    dmr_buildVoiceLc(lc, false, 2357322, 0xFFFFFF);
    REQUIRE(dmr_parseVoiceLc(lc, &call));
    REQUIRE_FALSE(call.groupCall);
    REQUIRE(call.dstId == 2357322);
    REQUIRE(call.srcId == 0xFFFFFF);
}

TEST_CASE("DMR link control parse reads privacy and refuses other opcodes",
          "[dmr][lc]")
{
    uint8_t lc[DMR_LC_LENGTH];
    struct dmrVoiceCall call;

    dmr_buildVoiceLc(lc, true, 9, 1234);
    lc[2] = 0x40; // Service options: privacy
    REQUIRE(dmr_parseVoiceLc(lc, &call));
    REQUIRE(call.encrypted);

    // The protect flag and reserved bit do not change the opcode
    lc[0] = 0x80 | DMR_FLCO_GROUP;
    REQUIRE(dmr_parseVoiceLc(lc, &call));

    // Talker alias header, GPS info: not a voice call
    for (uint8_t flco : { 0x04, 0x08, 0x05 }) {
        lc[0] = flco;
        call.dstId = 77;
        REQUIRE_FALSE(dmr_parseVoiceLc(lc, &call));
        REQUIRE(call.dstId == 77); // Untouched
    }
}

TEST_CASE("DMR repeater wake-up control block", "[dmr][lc]")
{
    uint8_t csbk[DMR_CSBK_LENGTH];
    memset(csbk, 0xAA, sizeof(csbk));

    dmr_buildWakeupCsbk(csbk, 3101003);

    const uint8_t expected[DMR_CSBK_LENGTH] = {
        0xB8, 0x00,       // Last block, BS_Dwn_Act, standard feature set
        0x00, 0x00,       // Reserved
        0xFF, 0xFF, 0xFF, // Every repeater
        0x2F, 0x51, 0x4B  // Source 3101003
    };

    REQUIRE(memcmp(csbk, expected, sizeof(csbk)) == 0);
}

/*
 * GPS Info vectors, ETSI TS 102 361-2 table 7.3. The bytes were encoded with a
 * separate Python script from clauses 7.2.15 to 7.2.17, and decoded back with
 * the arithmetic-shift decoder of OpenGD77 (decodeGPSPosition() in
 * firmware/source/user_interface/uiUtilities.c), which agrees to the step.
 */
TEST_CASE("DMR GPS Info link control positions", "[dmr][lc][gps]")
{
    struct Vector {
        uint8_t lc[9];
        int32_t latitude;
        int32_t longitude;
        uint8_t error;
    };

    static const Vector vectors[] = {
        // Equator, prime meridian
        { { 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
          0,
          0,
          DMR_POS_ERROR_2M },
        // Furthest north and east: one step short of 90 and 180
        { { 0x08, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x7F, 0xFF, 0xFF },
          89999989,
          179999989,
          DMR_POS_ERROR_2M },
        // South pole and 180 west, the most negative values
        { { 0x08, 0x00, 0x0F, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00 },
          -90000000,
          -180000000,
          DMR_POS_ERROR_UNKNOWN },
        // One step south and west of the origin
        { { 0x08, 0x00, 0x07, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
          -11,
          -11,
          DMR_POS_ERROR_2KM },
        // Memphis, 35.1495 N 90.0490 W
        { { 0x08, 0x00, 0x03, 0x7F, 0xEE, 0x29, 0x31, 0xFD, 0x8B },
          35149502,
          -90048999,
          DMR_POS_ERROR_20M },
        // Sydney, 33.8688 S 151.2093 E
        { { 0x08, 0x00, 0x04, 0xD7, 0x0D, 0xA0, 0xCF, 0xD4, 0xBF },
          -33868800,
          151209297,
          DMR_POS_ERROR_200M },
    };

    for (const Vector &v : vectors) {
        struct dmrGpsInfo gps;

        REQUIRE(dmr_parseGpsInfoLc(v.lc, &gps) == 0);
        REQUIRE(gps.latitude == v.latitude);
        REQUIRE(gps.longitude == v.longitude);
        REQUIRE(gps.error == v.error);
    }
}

TEST_CASE("DMR GPS Info ignores reserved bits", "[dmr][lc][gps]")
{
    // Reserved bits of octets 0 and 2 set, around a 2 m fix at the origin
    const uint8_t lc[] = {
        0x48, 0x00, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    struct dmrGpsInfo gps;

    REQUIRE(dmr_parseGpsInfoLc(lc, &gps) == 0);
    REQUIRE(gps.error == DMR_POS_ERROR_2M);
    REQUIRE(gps.latitude == 0);
    REQUIRE(gps.longitude == 0);
}

TEST_CASE("DMR GPS Info refuses other link controls", "[dmr][lc][gps]")
{
    uint8_t lc[] = { 0x08, 0x00, 0x03, 0x7F, 0xEE, 0x29, 0x31, 0xFD, 0x8B };
    struct dmrGpsInfo gps;
    gps.latitude = 1;
    gps.longitude = 2;
    gps.error = 3;

    SECTION("Protected")
    {
        lc[0] |= 0x80;
        REQUIRE(dmr_parseGpsInfoLc(lc, &gps) == -EACCES);
    }

    SECTION("Manufacturer feature set")
    {
        lc[1] = 0x10;
        REQUIRE(dmr_parseGpsInfoLc(lc, &gps) == -EINVAL);
    }

    SECTION("Other opcodes")
    {
        for (uint8_t flco : { 0x00, 0x03, 0x04, 0x07, 0x09 }) {
            lc[0] = flco;
            REQUIRE(dmr_parseGpsInfoLc(lc, &gps) == -EINVAL);
        }
    }

    REQUIRE(gps.latitude == 1);
    REQUIRE(gps.longitude == 2);
    REQUIRE(gps.error == 3);
}

/* "OpenRTX", 7-bit, whole in the header; packing cross-checked with OpenGD77 */
static constexpr uint8_t TA_HEADER_OPENRTX[] = { 0x04, 0x00, 0x0F, 0x3F, 0x86,
                                                 0x5D, 0xD4, 0xAA, 0x58 };

TEST_CASE("DMR talker alias header link control", "[dmr][lc][ta]")
{
    struct dmrTalkerAliasLc ta;
    const uint8_t data[DMR_TA_DATA_LENGTH] = { 0x01, 0x3F, 0x86, 0x5D,
                                               0xD4, 0xAA, 0x58 };

    REQUIRE(dmr_parseTalkerAliasLc(TA_HEADER_OPENRTX, &ta) == 0);
    REQUIRE(ta.block == 0);
    REQUIRE(ta.format == DMR_TA_FORMAT_7BIT);
    REQUIRE(ta.length == 7);
    REQUIRE(memcmp(ta.data, data, sizeof(data)) == 0);

    // Format and length take the top seven bits of octet 2
    const uint8_t utf16[] = { 0x04, 0x00, 0xDA, 0x75, 0x35,
                              0x53, 0xF0, 0x00, 0x20 };
    REQUIRE(dmr_parseTalkerAliasLc(utf16, &ta) == 0);
    REQUIRE(ta.format == DMR_TA_FORMAT_UTF16);
    REQUIRE(ta.length == 13);
    REQUIRE(ta.data[0] == 0x00);
}

TEST_CASE("DMR talker alias block link controls", "[dmr][lc][ta]")
{
    // Block 1 off the air, as logged in DSD-FME's dsd_alias.c: "Joann"
    uint8_t lc[] = { 0x05, 0x00, 0x4A, 0x6F, 0x61, 0x6E, 0x6E, 0x00, 0xFF };
    struct dmrTalkerAliasLc ta;

    for (uint8_t block = 1; block <= 3; block++) {
        lc[0] = DMR_FLCO_TA_HEADER + block;
        REQUIRE(dmr_parseTalkerAliasLc(lc, &ta) == 0);
        REQUIRE(ta.block == block);
        REQUIRE(memcmp(ta.data, &lc[2], DMR_TA_DATA_LENGTH) == 0);
    }
}

TEST_CASE("DMR talker alias refuses other link controls", "[dmr][lc][ta]")
{
    uint8_t lc[9];
    struct dmrTalkerAliasLc ta = {};
    ta.block = 9;

    memcpy(lc, TA_HEADER_OPENRTX, sizeof(lc));
    lc[0] |= 0x80;
    REQUIRE(dmr_parseTalkerAliasLc(lc, &ta) == -EACCES);

    memcpy(lc, TA_HEADER_OPENRTX, sizeof(lc));
    lc[1] = 0x10;
    REQUIRE(dmr_parseTalkerAliasLc(lc, &ta) == -EINVAL);

    for (uint8_t flco : { 0x00, 0x03, 0x08 }) {
        lc[0] = flco;
        lc[1] = 0x00;
        REQUIRE(dmr_parseTalkerAliasLc(lc, &ta) == -EINVAL);
    }

    REQUIRE(ta.block == 9);
}
