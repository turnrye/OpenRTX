/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The ring of received AMBE+2 frames a debug console prints (dmr_dump.h):
 * nothing before it starts or after it stops, the frames of a burst in order,
 * the start of a call, and a ring overrun.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#include "core/dmr_dump.h"

/* A burst's three frames, each filled with its frame number's low byte. */
static void burst(uint32_t first, uint8_t out[3 * DMR_VOICE_FRAME_LENGTH])
{
    for (uint32_t f = 0; f < 3; f++)
        std::memset(&out[f * DMR_VOICE_FRAME_LENGTH],
                    static_cast<uint8_t>(first + f), DMR_VOICE_FRAME_LENGTH);
}

TEST_CASE("DMR dump keeps a call's frames once started, drops overwritten ones",
          "[dmr]")
{
    uint8_t payload[3 * DMR_VOICE_FRAME_LENGTH];
    uint8_t f[DMR_VOICE_FRAME_LENGTH];

    // Nothing is kept before the ring is started
    burst(0, payload);
    dmrDump_frames(payload, 3);
    REQUIRE(dmrDump_count() == 0);
    REQUIRE_FALSE(dmrDump_started());
    REQUIRE(dmrDump_start());
    REQUIRE(dmrDump_start()); // once
    REQUIRE(dmrDump_started());

    // Frames before the call
    dmrDump_frames(payload, 3);
    REQUIRE(dmrDump_count() == 3);

    dmrDump_callStart();
    REQUIRE(dmrDump_callFirst() == 3);
    REQUIRE_FALSE(dmrDump_read(3, f)); // not kept yet

    for (uint32_t n = 3; n < 3 + 3 * 100; n += 3) {
        burst(n, payload);
        dmrDump_frames(payload, 3);
    }
    REQUIRE(dmrDump_count() == 303);

    // Within the ring: each frame as it was kept
    REQUIRE(dmrDump_read(302, f));
    REQUIRE(f[0] == static_cast<uint8_t>(302));
    REQUIRE(f[DMR_VOICE_FRAME_LENGTH - 1] == static_cast<uint8_t>(302));
    REQUIRE(dmrDump_read(303 - DMR_DUMP_FRAMES, f));
    REQUIRE(f[0] == static_cast<uint8_t>(303 - DMR_DUMP_FRAMES));

    // The call's first frames are overwritten by now
    REQUIRE_FALSE(dmrDump_read(dmrDump_callFirst(), f));
    REQUIRE_FALSE(dmrDump_read(302 - DMR_DUMP_FRAMES, f));

    // Stopped: the ring freed, nothing kept or read, the count kept
    dmrDump_stop();
    REQUIRE_FALSE(dmrDump_started());
    REQUIRE_FALSE(dmrDump_read(302, f));
    dmrDump_frames(payload, 3);
    REQUIRE(dmrDump_count() == 303);

    // Started again: a new ring, the count goes on
    REQUIRE(dmrDump_start());
    dmrDump_frames(payload, 3);
    REQUIRE(dmrDump_count() == 306);
    REQUIRE(dmrDump_read(305, f));
    dmrDump_stop();
}
