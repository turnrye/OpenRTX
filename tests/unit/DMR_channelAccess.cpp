/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <set>

#include "protocols/DMR/ChannelAccess.h"

/* Step every 10 ms, the rtx thread's pace, until it sends or gives up. */
static long long runUntilDone(struct dmrPoliteAccess &access, long long now,
                              long long busyUntil, enum dmrPoliteStep &step)
{
    do {
        step = dmrPolite_step(&access, now >= busyUntil, now);
        if (step != DMR_POLITE_WAIT)
            break;
        now += 10;
    } while (now < 10000);

    return now;
}

TEST_CASE("DMR polite access sends at once on an idle channel", "[dmr][access]")
{
    struct dmrPoliteAccess access;
    dmrPolite_start(&access, 5000, 1);
    REQUIRE(dmrPolite_step(&access, true, 5000) == DMR_POLITE_SEND);
}

TEST_CASE("DMR polite access sends once the channel goes idle in the search",
          "[dmr][access]")
{
    struct dmrPoliteAccess access;
    dmrPolite_start(&access, 0, 1);

    enum dmrPoliteStep step;
    long long sent = runUntilDone(access, 0, 300, step);
    REQUIRE(step == DMR_POLITE_SEND);
    REQUIRE(sent == 300);
}

TEST_CASE("DMR polite access holds off after a busy idle search",
          "[dmr][access]")
{
    for (uint32_t seed = 1; seed < 50; seed++) {
        struct dmrPoliteAccess access;
        dmrPolite_start(&access, 0, seed);

        // Busy through the 540 ms search, idle from 600 ms on
        enum dmrPoliteStep step;
        long long sent = runUntilDone(access, 0, 600, step);
        REQUIRE(step == DMR_POLITE_SEND);

        // Not before the search ends, nor later than the longest holdoff
        REQUIRE(sent >= 600);
        REQUIRE(sent <= 540 + 1000 + 10);
    }
}

TEST_CASE("DMR polite access holdoffs differ with the seed", "[dmr][access]")
{
    std::set<long long> times;
    for (uint32_t seed = 1; seed < 20; seed++) {
        struct dmrPoliteAccess access;
        dmrPolite_start(&access, 0, seed * 7919);
        enum dmrPoliteStep step;
        times.insert(runUntilDone(access, 0, 541, step));
    }

    REQUIRE(times.size() > 5);
}

TEST_CASE("DMR polite access gives up on a channel that stays busy",
          "[dmr][access]")
{
    struct dmrPoliteAccess access;
    dmrPolite_start(&access, 1000, 0); // A zero seed still draws holdoffs

    enum dmrPoliteStep step;
    long long end = runUntilDone(access, 1000, 1000000, step);
    REQUIRE(step == DMR_POLITE_GIVE_UP);
    REQUIRE(end == 1000 + 3000);

    // Never sent over a busy channel, even with a holdoff just over
    dmrPolite_start(&access, 0, 3);
    for (long long t = 0; t < 3000; t += 10)
        REQUIRE(dmrPolite_step(&access, false, t) == DMR_POLITE_WAIT);
}
