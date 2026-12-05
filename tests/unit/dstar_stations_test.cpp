/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include "core/dstar_stations.h"
#include "core/stations.h"

/**
 * A D-STAR transmission from my as the RTX status shows it.
 */
static rtxStatus_t heard(const char *my)
{
    rtxStatus_t status;

    memset(&status, 0, sizeof(status));
    status.opMode = OPMODE_DSTAR;
    status.lsfOk = true;
    strncpy(status.dstarRxMy, my, sizeof(status.dstarRxMy) - 1);

    return status;
}

/**
 * The end of a transmission, so the next test starts from silence.
 */
static void silence()
{
    rtxStatus_t status;

    memset(&status, 0, sizeof(status));
    status.opMode = OPMODE_DSTAR;
    dstarStations_update(&status, 0);
}

TEST_CASE("dstar_stations: a transmission marks its station heard once",
          "[stations][dstar]")
{
    REQUIRE(stations_init() == 0);

    rtxStatus_t status = heard("JA1ABC");
    dstarStations_update(&status, 100);

    const struct station *s = stations_find("JA1ABC");
    REQUIRE(s != nullptr);
    CHECK(s->carrier == STATION_CARRIER_DSTAR);
    CHECK(s->carriers == (1 << STATION_CARRIER_DSTAR));
    CHECK(s->lastHeard == 100);
    CHECK(s->text[0] == '\0');

    // Later updates of the same transmission do not stamp it again
    dstarStations_update(&status, 105);
    CHECK(s->lastHeard == 100);

    // The text message comes later, in the slow data
    strcpy(status.dstarRxText, "Hello");
    dstarStations_update(&status, 106);
    CHECK(strcmp(s->text, "Hello") == 0);

    // A header from another station starts a transmission without a gap
    rtxStatus_t next = heard("DL1ABC");
    dstarStations_update(&next, 110);
    REQUIRE(stations_find("DL1ABC") != nullptr);
    CHECK(stations_find("DL1ABC")->lastHeard == 110);

    silence();
    dstarStations_update(&status, 200);
    CHECK(stations_find("JA1ABC")->lastHeard == 200);

    silence();
    stations_terminate();
}

TEST_CASE("dstar_stations: nothing is heard without a header",
          "[stations][dstar]")
{
    REQUIRE(stations_init() == 0);

    rtxStatus_t status = heard("JA1ABC");
    status.lsfOk = false;
    dstarStations_update(&status, 100);
    CHECK(stations_find("JA1ABC") == nullptr);

    status = heard("JA1ABC");
    status.opMode = OPMODE_M17;
    dstarStations_update(&status, 100);
    CHECK(stations_find("JA1ABC") == nullptr);

    silence();
    stations_terminate();
}
