/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdlib>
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

/* Build a GPS Info link control, then read it back. */
static struct dmrGpsInfo gpsRoundTrip(int32_t latitude, int32_t longitude,
                                      uint8_t error, uint8_t *lc)
{
    struct dmrGpsInfo in = { latitude, longitude, error };
    struct dmrGpsInfo out;

    dmr_buildGpsInfoLc(lc, &in);
    REQUIRE(dmr_parseGpsInfoLc(lc, &out) == 0);
    return out;
}

TEST_CASE("DMR GPS Info link control builds the vectors back", "[dmr][lc][gps]")
{
    // The vectors the parser is checked on, which sit on a step each
    struct Vector {
        uint8_t lc[DMR_LC_LENGTH];
        int32_t latitude;
        int32_t longitude;
        uint8_t error;
    };

    static const Vector vectors[] = {
        { { 0x08, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0x7F, 0xFF, 0xFF },
          89999989,
          179999989,
          DMR_POS_ERROR_2M },
        { { 0x08, 0x00, 0x0F, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00 },
          -90000000,
          -180000000,
          DMR_POS_ERROR_UNKNOWN },
        { { 0x08, 0x00, 0x07, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
          -11,
          -11,
          DMR_POS_ERROR_2KM },
        { { 0x08, 0x00, 0x03, 0x7F, 0xEE, 0x29, 0x31, 0xFD, 0x8B },
          35149502,
          -90048999,
          DMR_POS_ERROR_20M },
        { { 0x08, 0x00, 0x04, 0xD7, 0x0D, 0xA0, 0xCF, 0xD4, 0xBF },
          -33868800,
          151209297,
          DMR_POS_ERROR_200M },
    };

    for (const Vector &v : vectors) {
        uint8_t lc[DMR_LC_LENGTH];
        struct dmrGpsInfo gps = { v.latitude, v.longitude, v.error };

        dmr_buildGpsInfoLc(lc, &gps);
        REQUIRE(memcmp(lc, v.lc, sizeof(lc)) == 0);
    }
}

TEST_CASE("DMR GPS Info link control round trip", "[dmr][lc][gps]")
{
    // One step is 180e6 / 2^24 = 10.7 millionths of a degree: rounding to
    // the nearest step is off by half a step at most
    static const int32_t HALF_STEP = 6;
    uint8_t lc[DMR_LC_LENGTH];

    for (int32_t lat = -89999000; lat <= 89999000; lat += 7654321) {
        for (int32_t lon = -179999000; lon <= 179999000; lon += 12345677) {
            struct dmrGpsInfo gps = gpsRoundTrip(lat, lon, 5, lc);
            REQUIRE(std::abs(gps.latitude - lat) <= HALF_STEP);
            REQUIRE(std::abs(gps.longitude - lon) <= HALF_STEP);
            REQUIRE(gps.error == 5);
        }
    }

    // Reserved bits are sent as zero, the link control is the standard one
    gpsRoundTrip(35149502, -90048999, 7, lc);
    REQUIRE(lc[0] == DMR_FLCO_GPS_INFO);
    REQUIRE(lc[1] == 0x00);
    REQUIRE((lc[2] & 0xF0) == 0x00);
    REQUIRE((lc[9] | lc[10] | lc[11]) == 0x00);
}

TEST_CASE("DMR GPS Info link control at the edges", "[dmr][lc][gps]")
{
    uint8_t lc[DMR_LC_LENGTH];

    // The north pole is past the last step, and held at it
    struct dmrGpsInfo gps = gpsRoundTrip(90000000, 0, 0, lc);
    REQUIRE(gps.latitude == 89999989);

    gps = gpsRoundTrip(-90000000, 0, 0, lc);
    REQUIRE(gps.latitude == -90000000);

    // 180 east is the antimeridian, sent as 180 west
    gps = gpsRoundTrip(0, 180000000, 0, lc);
    REQUIRE(gps.longitude == -180000000);

    gps = gpsRoundTrip(0, -180000000, 0, lc);
    REQUIRE(gps.longitude == -180000000);
}

TEST_CASE("DMR position error classes", "[dmr][lc][gps]")
{
    REQUIRE(dmr_positionError(0) == DMR_POS_ERROR_2M);
    REQUIRE(dmr_positionError(1) == DMR_POS_ERROR_2M);
    REQUIRE(dmr_positionError(2) == DMR_POS_ERROR_20M);
    REQUIRE(dmr_positionError(19) == DMR_POS_ERROR_20M);
    REQUIRE(dmr_positionError(20) == DMR_POS_ERROR_200M);
    REQUIRE(dmr_positionError(199) == DMR_POS_ERROR_200M);
    REQUIRE(dmr_positionError(200) == DMR_POS_ERROR_2KM);
    REQUIRE(dmr_positionError(1999) == DMR_POS_ERROR_2KM);
    REQUIRE(dmr_positionError(2000) == DMR_POS_ERROR_20KM);
    REQUIRE(dmr_positionError(19999) == DMR_POS_ERROR_20KM);
    REQUIRE(dmr_positionError(20000) == DMR_POS_ERROR_200KM);
    REQUIRE(dmr_positionError(200000) == DMR_POS_ERROR_200KM);
    REQUIRE(dmr_positionError(200001) == DMR_POS_ERROR_OVER);
    REQUIRE(dmr_positionError(UINT32_MAX) == DMR_POS_ERROR_OVER);
}

TEST_CASE("DMR talker alias link control builds back what was parsed",
          "[dmr][lc][ta]")
{
    const uint8_t block[] = { 0x06, 0x00, 0x4A, 0x6F, 0x61,
                              0x6E, 0x6E, 0x00, 0xFF };
    struct dmrTalkerAliasLc ta;
    uint8_t lc[DMR_LC_LENGTH];

    for (const uint8_t *in : { TA_HEADER_OPENRTX, block }) {
        REQUIRE(dmr_parseTalkerAliasLc(in, &ta) == 0);
        memset(lc, 0xAA, sizeof(lc));
        dmr_buildTalkerAliasLc(lc, &ta);
        REQUIRE(memcmp(lc, in, 9) == 0);
        REQUIRE((lc[9] | lc[10] | lc[11]) == 0x00);
    }

    // Only the lowest bit of the header's first data byte is sent
    REQUIRE(dmr_parseTalkerAliasLc(TA_HEADER_OPENRTX, &ta) == 0);
    ta.data[0] = 0xFE;
    dmr_buildTalkerAliasLc(lc, &ta);
    REQUIRE(lc[2] == 0x0E);
}
