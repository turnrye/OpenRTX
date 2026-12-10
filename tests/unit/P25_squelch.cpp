/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The squelch modes of a P25 subscriber, against the receive conditions of
 * TIA-102.BAAD-B 6.1.1.3 (group calls) and 6.4.1.3 (unit-to-unit calls).
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

#include "rtx/P25Squelch.hpp"

static constexpr uint16_t OUR_NAC = 0x293;
static constexpr uint16_t OTHER_NAC = 0x123;
static constexpr uint32_t OUR_ID = 1234567;
static constexpr uint32_t OTHER_ID = 7654321;
static constexpr uint32_t OUR_TG = 10100;
static constexpr uint32_t OTHER_TG = 10200;
static constexpr uint32_t ALL_CALL = 0xFFFF;

TEST_CASE("P25 normal squelch checks the NAC only", "[p25][squelch]")
{
    P25Squelch sq;
    sq.configure(P25Squelch::MODE_NORMAL, OUR_NAC, OUR_ID, OUR_TG);

    CHECK(sq.nacPasses(OUR_NAC));
    CHECK_FALSE(sq.nacPasses(OTHER_NAC));
    CHECK(sq.callPasses(false, OUR_TG));
    CHECK(sq.callPasses(false, OTHER_TG));
    CHECK(sq.callPasses(true, OTHER_ID));
}

TEST_CASE("P25 selective squelch checks the NAC and the destination",
          "[p25][squelch]")
{
    P25Squelch sq;
    sq.configure(P25Squelch::MODE_SELECTIVE, OUR_NAC, OUR_ID, OUR_TG);

    CHECK(sq.nacPasses(OUR_NAC));
    CHECK_FALSE(sq.nacPasses(OTHER_NAC));

    SECTION("Group calls play to our talkgroup or All Call")
    {
        CHECK(sq.callPasses(false, OUR_TG));
        CHECK(sq.callPasses(false, ALL_CALL));
        CHECK_FALSE(sq.callPasses(false, OTHER_TG));
    }

    SECTION("Unit-to-unit calls play to our ID only")
    {
        CHECK(sq.callPasses(true, OUR_ID));
        CHECK_FALSE(sq.callPasses(true, OTHER_ID));
        CHECK_FALSE(sq.callPasses(true, OUR_TG));
    }
}

TEST_CASE("P25 receive NAC $F7E accepts any NAC", "[p25][squelch]")
{
    P25Squelch sq;
    sq.configure(P25Squelch::MODE_SELECTIVE, P25Squelch::NAC_ANY, OUR_ID,
                 OUR_TG);

    CHECK(sq.nacPasses(OUR_NAC));
    CHECK(sq.nacPasses(OTHER_NAC));
    CHECK_FALSE(sq.callPasses(false, OTHER_TG));
}

TEST_CASE("P25 monitor squelch plays any NAC and any destination",
          "[p25][squelch]")
{
    P25Squelch sq;
    sq.configure(P25Squelch::MODE_MONITOR, OUR_NAC, OUR_ID, OUR_TG);

    CHECK(sq.nacPasses(OUR_NAC));
    CHECK(sq.nacPasses(OTHER_NAC));
    CHECK(sq.callPasses(false, OTHER_TG));
    CHECK(sq.callPasses(true, OTHER_ID));
}

TEST_CASE("P25 squelch leaves Monitor for the configured mode",
          "[p25][squelch]")
{
    P25Squelch sq;
    sq.configure(P25Squelch::MODE_MONITOR, OUR_NAC, OUR_ID, OUR_TG);
    sq.configure(P25Squelch::MODE_SELECTIVE, OUR_NAC, OUR_ID, OUR_TG);

    CHECK_FALSE(sq.nacPasses(OTHER_NAC));
    CHECK_FALSE(sq.callPasses(false, OTHER_TG));
}

TEST_CASE("P25 private squelch plays calls to us and emergency calls",
          "[p25][squelch]")
{
    P25Squelch sq;
    sq.configure(P25Squelch::MODE_PRIVATE, OUR_NAC, OUR_ID, OUR_TG);

    CHECK(sq.nacPasses(OUR_NAC));
    CHECK_FALSE(sq.nacPasses(OTHER_NAC));

    SECTION("Unit-to-unit calls play to our ID only")
    {
        CHECK(sq.callPasses(true, OUR_ID));
        CHECK_FALSE(sq.callPasses(true, OTHER_ID));
    }

    SECTION("Group calls play only as emergency calls")
    {
        CHECK_FALSE(sq.callPasses(false, OUR_TG));
        CHECK_FALSE(sq.callPasses(false, ALL_CALL));
        CHECK(sq.callPasses(false, OUR_TG, true));
        CHECK(sq.callPasses(false, OTHER_TG, true));
    }

    SECTION("The monitor plays everything")
    {
        sq.configure(P25Squelch::MODE_MONITOR, OUR_NAC, OUR_ID, OUR_TG);
        CHECK(sq.callPasses(false, OTHER_TG));
        CHECK(sq.callPasses(true, OTHER_ID));
    }
}
