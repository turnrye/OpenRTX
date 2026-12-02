/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

#include "core/volume.h"

/* Default CONFIG_VOLUME_HYSTERESIS: a still level may lag the knob by less. */
static constexpr uint8_t HYSTERESIS = 4;

/* Feed the same reading until the average settles. */
static void settle(struct volumeFilter *filter, uint8_t sample)
{
    for (int i = 0; i < 16; i++)
        volume_update(filter, sample);
}

TEST_CASE("Volume filter starts at the first reading", "[core][volume]")
{
    struct volumeFilter filter;
    volume_init(&filter, 100);
    REQUIRE(filter.level == 100);
    REQUIRE_FALSE(volume_update(&filter, 100));
    REQUIRE(filter.level == 100);
}

TEST_CASE("Volume filter ignores jitter of a still knob", "[core][volume]")
{
    static constexpr uint8_t noise[] = { 103, 97, 102, 98, 101, 99, 103, 97 };
    struct volumeFilter filter;
    volume_init(&filter, 100);

    for (uint8_t sample : noise)
        REQUIRE_FALSE(volume_update(&filter, sample));

    REQUIRE(filter.level == 100);
}

TEST_CASE("Volume filter follows a knob turn", "[core][volume]")
{
    struct volumeFilter filter;
    volume_init(&filter, 100);

    SECTION("Up")
    {
        settle(&filter, 140);
        REQUIRE(filter.level > 140 - HYSTERESIS);
        REQUIRE(filter.level <= 140);
    }

    SECTION("Down")
    {
        settle(&filter, 60);
        REQUIRE(filter.level >= 60);
        REQUIRE(filter.level < 60 + HYSTERESIS);
    }

    SECTION("First update of a large step reports a change")
    {
        REQUIRE(volume_update(&filter, 140));
        REQUIRE(filter.level == 120);
    }
}

TEST_CASE("Volume filter reaches both ends of the scale", "[core][volume]")
{
    struct volumeFilter filter;
    volume_init(&filter, 128);

    settle(&filter, 0);
    REQUIRE(filter.level == 0);

    settle(&filter, 255);
    REQUIRE(filter.level == 255);

    /* One step off an end is still jitter. */
    settle(&filter, 254);
    REQUIRE(filter.level == 255);
}
