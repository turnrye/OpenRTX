/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

#include "Id5100Fan.hpp"

using namespace id5100;

static constexpr uint8_t OFF = 0x00, LOW = 0x3B, MID = 0x96, FAST = 0xFF;
static constexpr uint8_t ROOM = 0x7A; // stock's initial reading
static constexpr uint8_t HIGH_POWER = 0, LOW_POWER = 2;

/** Run the rule every 100 ms from from to to, return its last code. */
static uint8_t run(Fan &f, long long from, long long to, bool keyed,
                   uint8_t power, uint8_t temp)
{
    uint8_t code = 0;
    for (long long t = from; t <= to; t += 100)
        code = f.update(t, keyed, power, temp);
    return code;
}

TEST_CASE("Fan is off in receive at room temperature", "[id5100][fan]")
{
    Fan f;
    REQUIRE(run(f, 0, 10000, false, HIGH_POWER, ROOM) == OFF);
}

TEST_CASE("Fan starts after 2 s keyed at High, runs on 60 s",
          "[id5100][fan]")
{
    Fan f;
    REQUIRE(run(f, 0, 1900, true, HIGH_POWER, ROOM) == OFF);
    REQUIRE(run(f, 2000, 2000, true, HIGH_POWER, ROOM) == MID);

    // Unkeyed after 2 s: held for 60 s from the last keyed pass, then off
    REQUIRE(run(f, 2100, 61900, false, HIGH_POWER, ROOM) == MID);
    REQUIRE(run(f, 62000, 62100, false, HIGH_POWER, ROOM) == OFF);
}

TEST_CASE("Fan waits 5 s at Low power", "[id5100][fan]")
{
    Fan f;
    REQUIRE(run(f, 0, 4900, true, LOW_POWER, ROOM) == OFF);
    REQUIRE(run(f, 5000, 5000, true, LOW_POWER, ROOM) == MID);
}

TEST_CASE("A short transmission starts no fan", "[id5100][fan]")
{
    Fan f;
    REQUIRE(run(f, 0, 1000, true, HIGH_POWER, ROOM) == OFF);
    REQUIRE(run(f, 1100, 30000, false, HIGH_POWER, ROOM) == OFF);
}

TEST_CASE("Fan follows the temperature with hysteresis", "[id5100][fan]")
{
    Fan f;
    REQUIRE(run(f, 0, 100, false, HIGH_POWER, 0xAE) == LOW);
    REQUIRE(run(f, 200, 300, false, HIGH_POWER, 0xA5) == LOW);
    REQUIRE(run(f, 400, 500, false, HIGH_POWER, 0xA0) == OFF);
    REQUIRE(run(f, 600, 700, false, HIGH_POWER, 0xBA) == MID);
    REQUIRE(run(f, 800, 900, false, HIGH_POWER, 0xD4) == FAST);
    REQUIRE(run(f, 1000, 1100, false, HIGH_POWER, 0xCE) == FAST);
    REQUIRE(run(f, 1200, 1300, false, HIGH_POWER, 0xCC) == MID);
    REQUIRE_FALSE(f.overTemp());
    REQUIRE(run(f, 1400, 1500, false, HIGH_POWER, 0xE5) == FAST);
    REQUIRE(f.overTemp());
}
