/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

extern "C" {
#include "core/call_session.h"
}

static constexpr uint8_t MODE = 4;              ///< Operating mode of the tests
static constexpr uint8_t OTHER_MODE = 2;        ///< Another operating mode
static constexpr freq_t FREQ = 446000000;       ///< Receive frequency
static constexpr freq_t OTHER_FREQ = 446012500; ///< Another one
static constexpr uint32_t HANG = 10000;         ///< Hang time, in ms
static constexpr const char *PEER = "1234567";  ///< The peer
static constexpr const char *THIRD = "7654321"; ///< Another station

/**
 * A session with no call seen yet.
 *
 * @return the session.
 */
static callSession idle()
{
    callSession s;
    memset(&s, 0, sizeof(s));
    return s;
}

/**
 * What the operating mode reports.
 *
 * @param seq: sequence number of the last directed call to us.
 * @param rxActive: that call is being received.
 * @param peer: its caller.
 * @param txActive: we transmit.
 * @return the activity.
 */
static callActivity activity(uint16_t seq, bool rxActive,
                             const char *peer = PEER, bool txActive = false)
{
    callActivity a;
    a.rxPeer = peer;
    a.rxSeq = seq;
    a.rxActive = rxActive;
    a.txActive = txActive;
    return a;
}

/**
 * Follow the radio on the mode and frequency of the tests.
 *
 * @param s: session.
 * @param a: activity.
 * @param now: current time, in ms.
 * @param latch: a call to us may begin a session.
 * @return the event.
 */
static callEvent tick(callSession &s, const callActivity &a, long long now,
                      bool latch = true)
{
    return callSession_update(&s, MODE, FREQ, HANG, latch, &a, now);
}

TEST_CASE("A dialled call session ends at its hang time", "[call]")
{
    callSession s = idle();
    REQUIRE_FALSE(callSession_active(&s));
    REQUIRE(callSession_begin(&s, MODE, FREQ, PEER, CALL_ORIGIN_DIALLED, 1000)
            == CALL_EVENT_BEGAN);
    REQUIRE(callSession_active(&s));
    REQUIRE(strcmp(s.peer, PEER) == 0);

    const callActivity quiet = activity(0, false);
    REQUIRE(tick(s, quiet, 1000 + HANG - 1) == CALL_EVENT_NONE);
    REQUIRE(callSession_remaining(&s, HANG, 1000 + HANG - 1) == 1);
    REQUIRE(tick(s, quiet, 1000 + HANG) == CALL_EVENT_ENDED);
    REQUIRE_FALSE(callSession_active(&s));
    REQUIRE(callSession_remaining(&s, HANG, 1000 + HANG) == 0);
    REQUIRE(callSession_end(&s) == CALL_EVENT_NONE);
}

TEST_CASE("Transmitting holds the call session, which restarts after", "[call]")
{
    callSession s = idle();
    callSession_begin(&s, MODE, FREQ, PEER, CALL_ORIGIN_DIALLED, 0);

    const callActivity tx = activity(0, false, PEER, true);
    REQUIRE(tick(s, tx, 5000) == CALL_EVENT_NONE);
    REQUIRE(tick(s, tx, 60000) == CALL_EVENT_NONE);
    REQUIRE(callSession_remaining(&s, HANG, 60000) == HANG);

    const callActivity quiet = activity(0, false);
    REQUIRE(tick(s, quiet, 61000) == CALL_EVENT_NONE);
    REQUIRE(tick(s, quiet, 61000 + HANG - 1) == CALL_EVENT_NONE);
    REQUIRE(tick(s, quiet, 61000 + HANG) == CALL_EVENT_ENDED);
}

TEST_CASE("A call to us latches a session on its first tick", "[call]")
{
    callSession s = idle();

    // A call heard before: its sequence number is known, not new.
    REQUIRE(tick(s, activity(3, false), 0) == CALL_EVENT_NONE);
    REQUIRE_FALSE(callSession_active(&s));

    REQUIRE(tick(s, activity(4, true), 100) == CALL_EVENT_BEGAN);
    REQUIRE(callSession_active(&s));
    REQUIRE(s.origin == CALL_ORIGIN_RECEIVED);
    REQUIRE(strcmp(s.peer, PEER) == 0);

    SECTION("it survives the gaps between overs")
    {
        REQUIRE(tick(s, activity(4, false), 2000) == CALL_EVENT_NONE);
        REQUIRE(tick(s, activity(5, true), 2000 + HANG - 1) == CALL_EVENT_NONE);
        REQUIRE(tick(s, activity(5, false), 3000 + HANG - 1)
                == CALL_EVENT_NONE);
        REQUIRE(callSession_active(&s));
        REQUIRE(tick(s, activity(5, false), 3000 + (2 * HANG))
                == CALL_EVENT_ENDED);
    }

    SECTION("another station calling neither takes it nor holds it")
    {
        REQUIRE(tick(s, activity(4, false), 1000) == CALL_EVENT_NONE);
        REQUIRE(tick(s, activity(5, true, THIRD), 2000) == CALL_EVENT_NONE);
        REQUIRE(strcmp(s.peer, PEER) == 0);
        REQUIRE(tick(s, activity(5, true, THIRD), 1000 + HANG)
                == CALL_EVENT_ENDED);

        // Its call, already seen, does not latch once the session ended.
        REQUIRE(tick(s, activity(5, true, THIRD), 1100 + HANG)
                == CALL_EVENT_NONE);
        REQUIRE_FALSE(callSession_active(&s));
    }
}

TEST_CASE("A call to us latches only where allowed", "[call]")
{
    callSession s = idle();
    tick(s, activity(0, false), 0);

    REQUIRE(tick(s, activity(1, true), 100, false) == CALL_EVENT_NONE);
    REQUIRE(tick(s, activity(1, true), 200) == CALL_EVENT_NONE);
    REQUIRE_FALSE(callSession_active(&s));

    // A call without a known caller does not latch either.
    REQUIRE(tick(s, activity(2, true, ""), 300) == CALL_EVENT_NONE);
    REQUIRE_FALSE(callSession_active(&s));
}

TEST_CASE("The first call seen latches only while it is received", "[call]")
{
    callSession a = idle();
    REQUIRE(tick(a, activity(7, false), 0) == CALL_EVENT_NONE);
    REQUIRE_FALSE(callSession_active(&a));

    callSession b = idle();
    REQUIRE(tick(b, activity(7, true), 0) == CALL_EVENT_BEGAN);
}

TEST_CASE("Leaving the mode or the frequency ends the call session", "[call]")
{
    const callActivity quiet = activity(0, false);
    callSession s = idle();

    callSession_begin(&s, MODE, FREQ, PEER, CALL_ORIGIN_DIALLED, 0);
    REQUIRE(callSession_update(&s, OTHER_MODE, FREQ, HANG, true, &quiet, 10)
            == CALL_EVENT_ENDED);

    callSession_begin(&s, MODE, FREQ, PEER, CALL_ORIGIN_DIALLED, 0);
    REQUIRE(callSession_update(&s, MODE, OTHER_FREQ, HANG, true, &quiet, 10)
            == CALL_EVENT_ENDED);
}

TEST_CASE("Dialling again moves the call session or restarts it", "[call]")
{
    callSession s = idle();
    callSession_begin(&s, MODE, FREQ, PEER, CALL_ORIGIN_DIALLED, 0);
    REQUIRE(callSession_begin(&s, MODE, FREQ, PEER, CALL_ORIGIN_DIALLED, 5000)
            == CALL_EVENT_NONE);
    REQUIRE(callSession_remaining(&s, HANG, 5000) == HANG);
    REQUIRE(callSession_begin(&s, MODE, FREQ, THIRD, CALL_ORIGIN_DIALLED, 6000)
            == CALL_EVENT_PEER);
    REQUIRE(strcmp(s.peer, THIRD) == 0);
    REQUIRE(callSession_end(&s) == CALL_EVENT_ENDED);
    REQUIRE(strcmp(s.peer, THIRD) == 0);
}
