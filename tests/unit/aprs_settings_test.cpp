/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The APRS settings' record: what is stored comes back, an older shorter
 * record takes the defaults for what it lacks, a later longer one keeps
 * what this layout knows, and a bad one changes nothing.
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <string>

#include "core/aprs_settings.h"
#include "core/beacon.h"

TEST_CASE("APRS settings: the address is the callsign and the SSID",
          "[aprs][settings]")
{
    char out[12];

    aprsSettings_address("N0CALL", 7, out, sizeof(out));
    CHECK(std::string(out) == "N0CALL-7");
    aprsSettings_address("N0CALL", 0, out, sizeof(out));
    CHECK(std::string(out) == "N0CALL");
    aprsSettings_address("KD5ABC", 15, out, sizeof(out));
    CHECK(std::string(out) == "KD5ABC-15");
}

TEST_CASE("APRS settings: the defaults beacon nowhere, on 144.390 MHz",
          "[aprs][settings]")
{
    const struct aprsSettings &d = aprsSettings_default;

    CHECK(d.beaconMethod == BEACON_OFF);
    CHECK(std::string(d.path) == "WIDE1-1,WIDE2-1");
    CHECK(d.frequency == 144390000u);
    CHECK(d.digiMode == 0);
    CHECK(d.symTable == '/');
}

TEST_CASE("APRS settings: a record comes back as it was", "[aprs][settings]")
{
    struct aprsSettings s = aprsSettings_default;
    s.ssid = 9;
    s.beaconMethod = BEACON_ADAPTIVE;
    s.beaconFixed = 1;
    s.beaconInterval = 120;
    s.beaconMaxInterval = 900;
    s.symTable = '\\';
    s.symCode = 'k';
    strcpy(s.path, "WIDE2-1");
    strcpy(s.comment, "mobile");
    s.fixedLat = 35149000;
    s.fixedLon = -90049000;
    s.frequency = 144800000;

    uint8_t rec[160];
    const size_t n = aprsSettings_encode(&s, rec, sizeof(rec));
    REQUIRE(n == aprsSettings_recordSize());
    CHECK(rec[0] == APRS_SETTINGS_VERSION);
    CHECK(n <= 120); // a 128-byte slot of the radio's store, framed

    struct aprsSettings back;
    memset(&back, 0, sizeof(back));
    REQUIRE(aprsSettings_decode(&back, rec, n) == 0);
    CHECK(memcmp(&back, &s, sizeof(s)) == 0);
}

TEST_CASE("APRS settings: an older, shorter record takes the defaults",
          "[aprs][settings]")
{
    struct aprsSettings s = aprsSettings_default;
    s.ssid = 3;
    strcpy(s.path, "WIDE1-1");

    uint8_t rec[160];
    size_t n = aprsSettings_encode(&s, rec, sizeof(rec));
    // A layout that ended after the comment
    const size_t shortLen = offsetof(struct aprsSettings, fixedLat);
    rec[1] = static_cast<uint8_t>(shortLen);
    n = APRS_SETTINGS_RECORD + shortLen;

    struct aprsSettings back = aprsSettings_default;
    back.frequency = 1;
    REQUIRE(aprsSettings_decode(&back, rec, n) == 0);
    CHECK(back.ssid == 3);
    CHECK(std::string(back.path) == "WIDE1-1");
    CHECK(back.frequency == aprsSettings_default.frequency);
    CHECK(back.digiHops == aprsSettings_default.digiHops);
}

TEST_CASE("APRS settings: a later, longer record keeps what this one knows",
          "[aprs][settings]")
{
    struct aprsSettings s = aprsSettings_default;
    s.ssid = 12;

    uint8_t rec[200];
    memset(rec, 0x5A, sizeof(rec));
    aprsSettings_encode(&s, rec, sizeof(rec));
    rec[0] = APRS_SETTINGS_VERSION + 1;
    rec[1] = static_cast<uint8_t>(sizeof(struct aprsSettings) + 20);

    struct aprsSettings back;
    REQUIRE(aprsSettings_decode(&back, rec,
                                APRS_SETTINGS_RECORD
                                    + sizeof(struct aprsSettings) + 20)
            == 0);
    CHECK(back.ssid == 12);
}

TEST_CASE("APRS settings: bad records change nothing, bad values are fixed",
          "[aprs][settings]")
{
    struct aprsSettings s = aprsSettings_default;
    s.ssid = 4;
    uint8_t rec[160];

    SECTION("erased EEPROM")
    {
        memset(rec, 0xFF, sizeof(rec));
        CHECK(aprsSettings_decode(&s, rec, sizeof(rec)) == -EINVAL);
        CHECK(s.ssid == 4);
    }

    SECTION("a length past the record")
    {
        size_t n = aprsSettings_encode(&s, rec, sizeof(rec));
        CHECK(aprsSettings_decode(&s, rec, n - 1) == -EINVAL);
    }

    SECTION("out of range values")
    {
        struct aprsSettings bad = aprsSettings_default;
        bad.ssid = 40;
        bad.beaconInterval = 5;
        bad.symCode = 0;
        memset(bad.path, 'W', sizeof(bad.path));
        bad.frequency = 0;
        size_t n = aprsSettings_encode(&bad, rec, sizeof(rec));
        REQUIRE(aprsSettings_decode(&s, rec, n) == 0);
        CHECK(s.ssid == 0);
        CHECK(s.beaconInterval == 30);
        CHECK(s.symCode == aprsSettings_default.symCode);
        CHECK(strlen(s.path) == sizeof(s.path) - 1);
        CHECK(s.frequency == APRS_FREQ_DEFAULT);
    }

    SECTION("too little room to encode")
    {
        CHECK(aprsSettings_encode(&s, rec, 10) == 0);
    }
}
