/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include "core/dstar_route.h"

/**
 * Normalise a repeater typed in RPT1.
 *
 * @param typed: what was typed.
 * @param out: the field as it goes on air, DSTAR_CALL_SIZE bytes.
 */
static void repeater(const char *typed, char *out)
{
    strncpy(out, typed, DSTAR_CALL_SIZE - 1);
    out[DSTAR_CALL_SIZE - 1] = '\0';
    dstarRoute_repeater(out);
}

TEST_CASE("D-STAR direct mode is DIRECT or nothing", "[dstar][route]")
{
    REQUIRE(dstarRoute_isDirect("DIRECT"));
    REQUIRE(dstarRoute_isDirect(""));
    REQUIRE(dstarRoute_isDirect("  "));
    REQUIRE_FALSE(dstarRoute_isDirect("W4BS   B"));
}

TEST_CASE("D-STAR repeater pads the callsign before the module",
          "[dstar][route]")
{
    char rpt[DSTAR_CALL_SIZE];

    repeater("W4BS B", rpt);
    REQUIRE(strcmp(rpt, "W4BS   B") == 0);

    repeater("w4bs   b", rpt);
    REQUIRE(strcmp(rpt, "W4BS   B") == 0);

    repeater("KJ4OVA C", rpt);
    REQUIRE(strcmp(rpt, "KJ4OVA C") == 0);

    repeater("W4BS", rpt);
    REQUIRE(strcmp(rpt, "W4BS   ") == 0);

    repeater("DIRECT", rpt);
    REQUIRE(strcmp(rpt, "DIRECT") == 0);
}

TEST_CASE("D-STAR gateway is the repeater with a G", "[dstar][route]")
{
    char rpt2[DSTAR_CALL_SIZE];

    dstarRoute_gateway("W4BS   B", rpt2);
    REQUIRE(strcmp(rpt2, "W4BS   G") == 0);

    dstarRoute_gateway("KJ4OVA C", rpt2);
    REQUIRE(strcmp(rpt2, "KJ4OVA G") == 0);
}
