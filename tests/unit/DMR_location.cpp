/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "protocols/DMR/LinkControl.h"
#include "protocols/DMR/Location.h"

/*
 * Position reports built by a separate Python script from the field layouts:
 * LIP from ETSI TS 100 392-18-1, LRRP from the SDRTrunk token classes. The
 * position is 51.5007 N, 0.1246 W.
 */

/* LIP short report: error < 20 m, 10 km/h, heading east, time unknown 0. */
static const uint8_t LIP[] = { 0x0F, 0xFE, 0x95, 0x12, 0x49,
                               0xF6, 0xA9, 0x14, 0x80, 0x00 };

/*
 * LRRP immediate location response: request ID 0x01020304, 2026-12-02
 * 15:37:26 UTC, a 2D point, speed 2550 hundredths, heading 45 * 2 degrees.
 */
static const uint8_t LRRP[] = { 0x07, 0x1A, 0x22, 0x04, 0x01, 0x02, 0x03,
                                0x04, 0x34, 0x1F, 0xAB, 0x04, 0xF9, 0x5A,
                                0x66, 0x49, 0x3E, 0xD5, 0x28, 0xFF, 0xE9,
                                0x51, 0x38, 0x6C, 0x09, 0xF6, 0x56, 0x2D };

static constexpr int32_t LAT = 51500700;
static constexpr int32_t LON = -124600;

TEST_CASE("DMR LIP short location report", "[dmr][data]")
{
    struct dmrLocation loc;
    uint8_t out[DMR_LIP_SHORT_LENGTH];

    REQUIRE(dmrLip_parse(LIP, sizeof(LIP), &loc) == 0);
    REQUIRE(loc.hasPosition == 1);
    REQUIRE(std::abs(loc.latitude - LAT) <= 11);
    REQUIRE(std::abs(loc.longitude - LON) <= 11);
    REQUIRE(loc.error == DMR_POS_ERROR_20M);
    REQUIRE(loc.speed == 100);
    REQUIRE(loc.heading == 90);

    REQUIRE(dmrLip_build(&loc, out, sizeof(out)) == DMR_LIP_SHORT_LENGTH);
    /* The time elapsed goes out as unknown. */
    REQUIRE((out[0] & 0x30) == 0x30);
    out[0] &= ~0x30;
    REQUIRE(memcmp(out, LIP, sizeof(LIP)) == 0);

    SECTION("Refused")
    {
        uint8_t other[sizeof(LIP)];

        memcpy(other, LIP, sizeof(LIP));
        other[0] |= 0x40;
        REQUIRE(dmrLip_parse(other, sizeof(other), &loc) == -ENOTSUP);
        REQUIRE(dmrLip_parse(LIP, sizeof(LIP) - 1, &loc) == -EPROTO);
        REQUIRE(dmrLip_build(&loc, out, sizeof(out) - 1) == -EMSGSIZE);
    }
}

TEST_CASE("DMR LIP speeds and extremes", "[dmr][data]")
{
    struct dmrLocation loc = {};
    struct dmrLocation back;
    uint8_t out[DMR_LIP_SHORT_LENGTH];

    /* Above 28 km/h the steps grow by 3.8 %: 29 is 16 * 1.038^16 km/h. */
    const uint16_t speeds[] = {
        0, 50, 280, 291, 1000, 10820, DMR_LOCATION_UNKNOWN
    };
    const uint16_t expect[] = {
        0, 50, 280, 291, 990, 10820, DMR_LOCATION_UNKNOWN
    };

    for (size_t i = 0; i < sizeof(speeds) / sizeof(speeds[0]); i++) {
        loc.speed = speeds[i];
        REQUIRE(dmrLip_build(&loc, out, sizeof(out)) > 0);
        REQUIRE(dmrLip_parse(out, sizeof(out), &back) == 0);
        REQUIRE(std::abs(back.speed - expect[i]) <= 10);
    }

    loc.speed = 0;
    loc.latitude = -90000000;
    loc.longitude = 179999990;
    loc.heading = 359;
    REQUIRE(dmrLip_build(&loc, out, sizeof(out)) > 0);
    REQUIRE(dmrLip_parse(out, sizeof(out), &back) == 0);
    REQUIRE(back.latitude == -90000000);
    REQUIRE(std::abs(back.longitude - 179999990) <= 11);
    REQUIRE(back.heading == 0);

    loc.latitude = 90000000;
    REQUIRE(dmrLip_build(&loc, out, sizeof(out)) > 0);
    REQUIRE(dmrLip_parse(out, sizeof(out), &back) == 0);
    REQUIRE(std::abs(back.latitude - 90000000) <= 11);
}

TEST_CASE("DMR LRRP immediate location response", "[dmr][data]")
{
    struct dmrLocation loc;
    uint8_t out[64];

    REQUIRE(dmrLrrp_parse(LRRP, sizeof(LRRP), &loc) == 0);
    REQUIRE(loc.type == DMR_LRRP_IMMEDIATE_RESPONSE);
    REQUIRE(loc.hasRequest == 1);
    REQUIRE(loc.requestId == 0x01020304);
    REQUIRE(loc.requestIdLength == 4);
    REQUIRE(loc.hasTime == 1);
    REQUIRE(loc.year == 2026);
    REQUIRE(loc.month == 12);
    REQUIRE(loc.day == 2);
    REQUIRE(loc.hour == 15);
    REQUIRE(loc.minute == 37);
    REQUIRE(loc.second == 26);
    REQUIRE(loc.hasPosition == 1);
    REQUIRE(std::abs(loc.latitude - LAT) <= 1);
    REQUIRE(std::abs(loc.longitude - LON) <= 1);
    REQUIRE(loc.speed == 255);
    REQUIRE(loc.heading == 90);
    REQUIRE(loc.result == 0);

    REQUIRE(dmrLrrp_buildResponse(&loc, out, sizeof(out)) == (int)sizeof(LRRP));
    REQUIRE(memcmp(out, LRRP, sizeof(LRRP)) == 0);
    REQUIRE(dmrLrrp_buildResponse(&loc, out, sizeof(LRRP) - 1) == -EMSGSIZE);
}

TEST_CASE("DMR LRRP other messages", "[dmr][data]")
{
    struct dmrLocation loc;

    SECTION("A request gives its ID")
    {
        /* Request ID 0x2A, then request flags whose layout is not known. */
        static const uint8_t req[] = { 0x05, 0x08, 0x22, 0x01, 0x2A,
                                       0x51, 0x40, 0x41, 0x42, 0x43 };

        REQUIRE(dmrLrrp_parse(req, sizeof(req), &loc) == -ENODATA);
        REQUIRE(loc.type == DMR_LRRP_IMMEDIATE_REQUEST);
        REQUIRE(loc.hasRequest == 1);
        REQUIRE(loc.requestId == 0x2A);
        REQUIRE(loc.requestIdLength == 1);
    }

    SECTION("A response without a fix")
    {
        /* Result 0x10, no GPS. */
        static const uint8_t noGps[] = { 0x07, 0x05, 0x22, 0x01,
                                         0x2A, 0x37, 0x10 };

        REQUIRE(dmrLrrp_parse(noGps, sizeof(noGps), &loc) == -ENODATA);
        REQUIRE(loc.result == 0x10);
    }

    SECTION("A long result code")
    {
        static const uint8_t init[] = { 0x07, 0x03, 0x37, 0x82, 0x00 };

        REQUIRE(dmrLrrp_parse(init, sizeof(init), &loc) == -ENODATA);
        REQUIRE(loc.result == 0x200);
    }

    SECTION("A circle and a 3D point")
    {
        /* Circle 2D, radius 1234 cm; then a point 3D, altitude 5000 cm. */
        static const uint8_t msg[] = {
            0x0D, 0x17, 0x51, 0x49, 0x3E, 0xD5, 0x28, 0xFF, 0xE9,
            0x51, 0x38, 0x04, 0xD2, 0x69, 0x49, 0x3E, 0xD5, 0x28,
            0xFF, 0xE9, 0x51, 0x38, 0x00, 0x13, 0x88,
        };

        REQUIRE(dmrLrrp_parse(msg, sizeof(msg), &loc) == 0);
        REQUIRE(loc.hasRadius == 1);
        REQUIRE(loc.radius == 1234);
        REQUIRE(loc.hasAltitude == 1);
        REQUIRE(loc.altitude == 5000);
        REQUIRE(std::abs(loc.latitude - LAT) <= 1);
    }

    SECTION("An unknown token keeps what came before")
    {
        static const uint8_t msg[] = {
            0x07, 0x0C, 0x66, 0x49, 0x3E, 0xD5, 0x28,
            0xFF, 0xE9, 0x51, 0x38, 0x99, 0x01, 0x02
        };

        REQUIRE(dmrLrrp_parse(msg, sizeof(msg), &loc) == 0);
        REQUIRE(loc.speed == DMR_LOCATION_UNKNOWN);
        REQUIRE(loc.heading == DMR_LOCATION_UNKNOWN);
    }

    SECTION("Cut short")
    {
        REQUIRE(dmrLrrp_parse(LRRP, 1, &loc) == -EPROTO);
        REQUIRE(dmrLrrp_parse(LRRP, sizeof(LRRP) - 1, &loc) == -EPROTO);
    }

    SECTION("Southern and eastern hemispheres round trip")
    {
        struct dmrLocation south = {};
        struct dmrLocation back;
        uint8_t out[64];

        south.latitude = -33856784;
        south.longitude = 151215297;
        south.speed = DMR_LOCATION_UNKNOWN;
        south.heading = DMR_LOCATION_UNKNOWN;
        int n = dmrLrrp_buildResponse(&south, out, sizeof(out));
        REQUIRE(n == 11);
        REQUIRE(dmrLrrp_parse(out, n, &back) == 0);
        REQUIRE(back.latitude == south.latitude);
        REQUIRE(back.longitude == south.longitude);
        REQUIRE(back.hasRequest == 0);
    }
}
