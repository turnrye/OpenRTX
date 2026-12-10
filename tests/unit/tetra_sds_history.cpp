/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

#include "protocols/TETRA/SdsHistory.h"

static constexpr uint32_t SENDER = 2002;
static constexpr uint32_t OTHER = 3003;
static constexpr uint8_t REF = 0x2A;

TEST_CASE("TETRA text sent again shows once", "[tetra][sds]")
{
    struct tetraSdsHistory history;
    tetraSdsHistory_reset(&history);

    REQUIRE(tetraSdsHistory_repeated(&history, SENDER, REF) == false);

    SECTION("The same transfer again is a repeat")
    {
        REQUIRE(tetraSdsHistory_repeated(&history, SENDER, REF));
        REQUIRE(tetraSdsHistory_repeated(&history, SENDER, REF));
    }

    SECTION("The next reference is a new message")
    {
        REQUIRE(tetraSdsHistory_repeated(&history, SENDER, REF + 1) == false);
        REQUIRE(tetraSdsHistory_repeated(&history, SENDER, REF) == false);
    }

    SECTION("Another sender with the same reference is a new message")
    {
        REQUIRE(tetraSdsHistory_repeated(&history, OTHER, REF) == false);
    }

    SECTION("Nothing is a repeat after a reset")
    {
        tetraSdsHistory_reset(&history);
        REQUIRE(tetraSdsHistory_repeated(&history, SENDER, REF) == false);
    }
}
