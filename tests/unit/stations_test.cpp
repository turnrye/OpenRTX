/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

extern "C" {
#include "core/stations.h"
}

#include <cstdio>
#include <cstring>

TEST_CASE("stations: a record per callsign, newest first", "[stations]")
{
    REQUIRE(stations_init() == 0);
    CHECK(stations_count() == 0);
    CHECK(stations_get(0) == nullptr);
    CHECK(stations_find("W1AW") == nullptr);

    station *s = stations_update("W1AW", STATION_CARRIER_DMR, 100);
    REQUIRE(s != nullptr);
    s->latitude = 42000000;
    s->valid = STATION_HAS_POSITION;
    stations_update("N2BP-7", STATION_CARRIER_DMR, 110);

    REQUIRE(stations_count() == 2);
    CHECK(strcmp(stations_get(0)->call, "N2BP-7") == 0);
    CHECK(strcmp(stations_get(1)->call, "W1AW") == 0);
    CHECK(stations_get(1)->latitude == 42000000);

    /* Heard again: to the front, fields kept, time updated */
    s = stations_update("w1aw", STATION_CARRIER_M17, 120);
    CHECK(stations_count() == 2);
    CHECK(stations_get(0) == s);
    CHECK(s->latitude == 42000000);
    CHECK(s->valid == STATION_HAS_POSITION);
    CHECK(s->lastHeard == 120);
    CHECK(s->carrier == STATION_CARRIER_M17);
    CHECK(s->carriers
          == ((1 << STATION_CARRIER_DMR) | (1 << STATION_CARRIER_M17)));
    CHECK(stations_find("W1AW") == s);

    CHECK(stations_update("", STATION_CARRIER_DMR, 1) == nullptr);
    CHECK(stations_update("TOOLONGCALL", STATION_CARRIER_DMR, 1) == nullptr);
    CHECK(stations_update(nullptr, STATION_CARRIER_DMR, 1) == nullptr);
}

TEST_CASE("stations: a full table drops the oldest", "[stations]")
{
    REQUIRE(stations_init() == 0);

    for (int i = 0; i < 70; i++) {
        char call[STATION_CALL_LEN];
        snprintf(call, sizeof(call), "N%d", i);
        stations_update(call, STATION_CARRIER_DMR, 1000 + i);
    }

    CHECK(stations_count() == 64);
    CHECK(strcmp(stations_get(0)->call, "N69") == 0);
    CHECK(strcmp(stations_get(63)->call, "N6") == 0);
    CHECK(stations_find("N5") == nullptr);

    /* Hearing an old one again keeps it from being next to go */
    stations_update("N6", STATION_CARRIER_DMR, 2000);
    stations_update("N70", STATION_CARRIER_DMR, 2001);
    CHECK(stations_find("N6") != nullptr);
    CHECK(stations_find("N7") == nullptr);
}

TEST_CASE("stations: remove and expire", "[stations]")
{
    REQUIRE(stations_init() == 0);
    stations_update("A", STATION_CARRIER_DMR, 100);
    stations_update("B", STATION_CARRIER_DMR, 200);
    stations_update("C", STATION_CARRIER_DMR, 300);

    stations_remove("B");
    stations_remove("nobody");
    stations_remove(nullptr);
    REQUIRE(stations_count() == 2);
    CHECK(strcmp(stations_get(0)->call, "C") == 0);
    CHECK(strcmp(stations_get(1)->call, "A") == 0);

    stations_expire(1000, 800); /* A at 100 is 900 s old */
    CHECK(stations_count() == 1);
    CHECK(strcmp(stations_get(0)->call, "C") == 0);

    stations_expire(5000, 800);
    CHECK(stations_count() == 0);
}

TEST_CASE("stations: a removed slot is reused", "[stations]")
{
    REQUIRE(stations_init() == 0);
    stations_update("A", STATION_CARRIER_DMR, 1);
    stations_update("B", STATION_CARRIER_DMR, 2);
    stations_remove("A");

    station *c = stations_update("C", STATION_CARRIER_M17, 3);
    REQUIRE(c != nullptr);
    CHECK(c->carriers == (1 << STATION_CARRIER_M17));
    CHECK(c->latitude == 0);
    REQUIRE(stations_count() == 2);
    CHECK(strcmp(stations_get(0)->call, "C") == 0);
    CHECK(strcmp(stations_get(1)->call, "B") == 0);

    stations_terminate();
    CHECK(stations_count() == 0);
    CHECK(stations_update("D", STATION_CARRIER_DMR, 4) == nullptr);
}
