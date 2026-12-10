/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstring>

#include "core/dmr_stations.h"
#include "core/stations.h"

/**
 * A DMR call from src as the RTX status shows it.
 */
static rtxStatus_t heard(uint32_t src)
{
    rtxStatus_t status;

    memset(&status, 0, sizeof(status));
    status.opMode = OPMODE_DMR;
    status.dmrLcValid = 1;
    status.dmrRxSrcId = src;
    status.dmrRxDstId = 91;
    status.dmrRxGroupCall = 1;

    return status;
}

/**
 * The end of a call, so the next test starts from silence.
 */
static void silence()
{
    rtxStatus_t status;

    memset(&status, 0, sizeof(status));
    status.opMode = OPMODE_DMR;
    dmrStations_update(&status, 0);
}

TEST_CASE("dmr_stations: a call marks its station heard, keyed by DMR ID",
          "[stations][dmr]")
{
    REQUIRE(stations_init() == 0);

    rtxStatus_t status = heard(3112345);
    dmrStations_update(&status, 100);

    const struct station *s = stations_find("3112345");
    REQUIRE(s != nullptr);
    CHECK(s->carrier == STATION_CARRIER_DMR);
    CHECK(s->carriers == (1 << STATION_CARRIER_DMR));
    CHECK(s->lastHeard == 100);
    CHECK(s->valid == 0);
    CHECK(s->text[0] == '\0');

    // Later updates of the same call do not stamp it again
    dmrStations_update(&status, 105);
    CHECK(s->lastHeard == 100);

    silence();
    dmrStations_update(&status, 200);
    CHECK(s->lastHeard == 200);
    CHECK(stations_count() == 1);

    silence();
    stations_terminate();
}

TEST_CASE("dmr_stations: the talker alias becomes the station's text",
          "[stations][dmr]")
{
    REQUIRE(stations_init() == 0);

    rtxStatus_t status = heard(2357322);
    dmrStations_update(&status, 10);

    // A partial alias goes in, and grows as the blocks arrive
    strcpy(status.dmrRxAlias, "AB1CDE ");
    dmrStations_update(&status, 11);
    CHECK(strcmp(stations_find("2357322")->text, "AB1CDE ") == 0);

    strcpy(status.dmrRxAlias, "AB1CDE Jane");
    status.dmrRxAliasDone = 1;
    dmrStations_update(&status, 12);
    CHECK(strcmp(stations_find("2357322")->text, "AB1CDE Jane") == 0);

    // The next call starts without an alias: the one heard before stays
    silence();
    status = heard(2357322);
    dmrStations_update(&status, 20);
    dmrStations_update(&status, 21);
    CHECK(strcmp(stations_find("2357322")->text, "AB1CDE Jane") == 0);

    silence();
    stations_terminate();
}

TEST_CASE("dmr_stations: a long alias is cut between two characters",
          "[stations][dmr]")
{
    REQUIRE(stations_init() == 0);

    // 42 ASCII bytes, then a two-byte character that does not fit
    rtxStatus_t status = heard(1234567);
    memset(status.dmrRxAlias, 'A', 42);
    strcpy(&status.dmrRxAlias[42], "\xC3\xA9tienne");
    dmrStations_update(&status, 10);
    dmrStations_update(&status, 10);

    const struct station *s = stations_find("1234567");
    REQUIRE(s != nullptr);
    CHECK(strlen(s->text) == 42);
    CHECK(s->text[41] == 'A');

    silence();
    stations_terminate();
}

TEST_CASE("dmr_stations: GPS Info gives a position, stale flags go",
          "[stations][dmr]")
{
    REQUIRE(stations_init() == 0);

    struct station *s = stations_update("3112345", STATION_CARRIER_M17, 50);
    REQUIRE(s != nullptr);
    s->valid = STATION_HAS_POSITION | STATION_HAS_ALTITUDE
             | STATION_HAS_VELOCITY;

    rtxStatus_t status = heard(3112345);
    dmrStations_update(&status, 100);
    CHECK(s->valid
          == (STATION_HAS_POSITION | STATION_HAS_ALTITUDE
              | STATION_HAS_VELOCITY));

    status.dmrRxGpsValid = 1;
    status.dmrRxLatitude = 35149502;
    status.dmrRxLongitude = -90048999;
    dmrStations_update(&status, 101);

    CHECK(s->latitude == 35149502);
    CHECK(s->longitude == -90048999);
    CHECK(s->valid == STATION_HAS_POSITION);
    CHECK(s->carrier == STATION_CARRIER_DMR);
    CHECK(s->carriers
          == ((1 << STATION_CARRIER_M17) | (1 << STATION_CARRIER_DMR)));

    silence();
    stations_terminate();
}

TEST_CASE("dmr_stations: a new call does not take the last call's alias",
          "[stations][dmr]")
{
    REQUIRE(stations_init() == 0);

    rtxStatus_t status = heard(1000001);
    dmrStations_update(&status, 10);
    strcpy(status.dmrRxAlias, "W1AW");
    status.dmrRxGpsValid = 1;
    status.dmrRxLatitude = 41714775;
    dmrStations_update(&status, 11);

    // Another station keys up while the status still shows the last alias
    status.dmrRxSrcId = 1000002;
    dmrStations_update(&status, 12);

    const struct station *s = stations_find("1000002");
    REQUIRE(s != nullptr);
    CHECK(s->text[0] == '\0');
    CHECK(s->valid == 0);

    // Then the RTX thread clears them
    status.dmrRxAlias[0] = '\0';
    status.dmrRxGpsValid = 0;
    dmrStations_update(&status, 13);
    CHECK(s->text[0] == '\0');
    CHECK(s->valid == 0);
    CHECK(strcmp(stations_find("1000001")->text, "W1AW") == 0);

    silence();
    stations_terminate();
}

TEST_CASE("dmr_stations: nothing is heard outside DMR or without a call",
          "[stations][dmr]")
{
    REQUIRE(stations_init() == 0);

    rtxStatus_t status = heard(3112345);
    status.dmrLcValid = 0;
    dmrStations_update(&status, 10);

    status = heard(3112345);
    status.opMode = OPMODE_M17;
    dmrStations_update(&status, 11);

    status = heard(0);
    dmrStations_update(&status, 12);

    CHECK(stations_count() == 0);

    silence();
    stations_terminate();
}

/**
 * A position report from src in packet data, as the RTX status shows it
 * outside a voice call.
 */
static rtxStatus_t reported(uint32_t src, int32_t lat, int32_t lon)
{
    rtxStatus_t status;

    memset(&status, 0, sizeof(status));
    status.opMode = OPMODE_DMR;
    status.dmrDataPosValid = 1;
    status.dmrDataSrcId = src;
    status.dmrDataLatitude = lat;
    status.dmrDataLongitude = lon;

    return status;
}

TEST_CASE("dmr_stations: an LRRP or LIP report gives a position",
          "[stations][dmr]")
{
    REQUIRE(stations_init() == 0);

    // Taken once two updates read it the same
    rtxStatus_t status = reported(3100001, 51507400, -127800);
    dmrStations_update(&status, 10);
    CHECK(stations_find("3100001") == nullptr);
    dmrStations_update(&status, 11);

    struct station *s = stations_find("3100001");
    REQUIRE(s != nullptr);
    CHECK(s->lastHeard == 11);
    CHECK(s->carrier == STATION_CARRIER_DMR);
    CHECK(s->valid == STATION_HAS_POSITION);
    CHECK(s->latitude == 51507400);
    CHECK(s->longitude == -127800);

    // The same report is not taken again
    dmrStations_update(&status, 20);
    CHECK(s->lastHeard == 11);

    // A new one is
    status.dmrDataLatitude = 51507500;
    dmrStations_update(&status, 30);
    dmrStations_update(&status, 31);
    CHECK(s->lastHeard == 31);
    CHECK(s->latitude == 51507500);

    stations_terminate();
}

TEST_CASE("dmr_stations: a report read half written is not taken",
          "[stations][dmr]")
{
    REQUIRE(stations_init() == 0);

    rtxStatus_t status = reported(3100002, 40712800, -74006000);
    dmrStations_update(&status, 10);
    dmrStations_update(&status, 10);
    REQUIRE(stations_count() == 1);

    // The next report's source is read before its coordinates are
    status.dmrDataSrcId = 3100003;
    dmrStations_update(&status, 20);
    status.dmrDataLatitude = 35149502;
    status.dmrDataLongitude = -90048999;
    dmrStations_update(&status, 21);
    CHECK(stations_find("3100003") == nullptr);

    dmrStations_update(&status, 22);
    const struct station *s = stations_find("3100003");
    REQUIRE(s != nullptr);
    CHECK(s->latitude == 35149502);
    CHECK(s->longitude == -90048999);
    CHECK(stations_find("3100002")->latitude == 40712800);

    // No report, or none from a station, is nothing heard
    status = reported(0, 1, 1);
    dmrStations_update(&status, 30);
    dmrStations_update(&status, 31);
    status = reported(3100004, 2, 2);
    status.dmrDataPosValid = 0;
    dmrStations_update(&status, 32);
    dmrStations_update(&status, 33);
    CHECK(stations_count() == 2);

    stations_terminate();
}
