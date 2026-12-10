/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include "core/m17_stations.h"
#include "core/stations.h"

/**
 * An M17 transmission from src as the RTX status shows it.
 */
static rtxStatus_t heard(const char *src)
{
    rtxStatus_t status;

    memset(&status, 0, sizeof(status));
    status.opMode = OPMODE_M17;
    status.lsfOk = true;
    strncpy(status.M17_src, src, sizeof(status.M17_src) - 1);

    return status;
}

/**
 * The end of a transmission, so the next test starts from silence.
 */
static void silence()
{
    rtxStatus_t status;

    memset(&status, 0, sizeof(status));
    status.opMode = OPMODE_M17;
    m17Stations_update(&status, 0);
}

TEST_CASE("m17_stations: a station is heard without a position",
          "[stations][m17]")
{
    REQUIRE(stations_init() == 0);

    // GNSS metadata without coordinates is no position
    rtxStatus_t status = heard("W1AW");
    status.M17_gnss.seq = 7;
    status.M17_gnss.valid = 4;
    m17Stations_update(&status, 100);

    const struct station *s = stations_find("W1AW");
    REQUIRE(s != nullptr);
    CHECK(s->carrier == STATION_CARRIER_M17);
    CHECK(s->carriers == (1 << STATION_CARRIER_M17));
    CHECK(s->lastHeard == 100);
    CHECK((s->valid & STATION_HAS_POSITION) == 0);

    // Later updates of the same transmission do not stamp it again
    m17Stations_update(&status, 105);
    CHECK(s->lastHeard == 100);

    silence();
    m17Stations_update(&status, 200);
    CHECK(s->lastHeard == 200);

    silence();
    stations_terminate();
}

TEST_CASE("m17_stations: GNSS metadata gives a position, stale flags go",
          "[stations][m17]")
{
    REQUIRE(stations_init() == 0);

    struct station *s = stations_update("N2BP", STATION_CARRIER_DMR, 50);
    REQUIRE(s != nullptr);
    s->altitude = 120;
    s->valid = STATION_HAS_POSITION | STATION_HAS_ALTITUDE;

    rtxStatus_t status = heard("N2BP");
    status.M17_gnss.seq = 8;
    status.M17_gnss.valid = 1 | 4;
    status.M17_gnss.latitude = 35149000;
    status.M17_gnss.longitude = -90049000;
    status.M17_gnss.speed = 40;
    status.M17_gnss.bearing = 370;
    m17Stations_update(&status, 100);

    CHECK(s->latitude == 35149000);
    CHECK(s->longitude == -90049000);
    CHECK(s->speed == 40);
    CHECK(s->course == 10);
    CHECK(s->valid == (STATION_HAS_POSITION | STATION_HAS_VELOCITY));
    CHECK(s->carriers
          == ((1 << STATION_CARRIER_DMR) | (1 << STATION_CARRIER_M17)));

    silence();
    stations_terminate();
}

TEST_CASE("m17_stations: the meta text becomes the station's text",
          "[stations][m17]")
{
    REQUIRE(stations_init() == 0);

    rtxStatus_t status = heard("K1ABC");
    m17Stations_update(&status, 10);
    CHECK(stations_find("K1ABC")->text[0] == '\0');

    strcpy(status.M17_meta_text, "Hello from the hill");
    m17Stations_update(&status, 11);
    CHECK(strcmp(stations_find("K1ABC")->text, "Hello from the hill") == 0);

    silence();
    stations_terminate();
}

TEST_CASE("m17_stations: nothing is heard outside M17 or without an LSF",
          "[stations][m17]")
{
    REQUIRE(stations_init() == 0);

    rtxStatus_t status = heard("W1AW");
    status.lsfOk = false;
    m17Stations_update(&status, 10);

    status = heard("W1AW");
    status.opMode = OPMODE_FM;
    m17Stations_update(&status, 11);

    CHECK(stations_count() == 0);

    silence();
    stations_terminate();
}
