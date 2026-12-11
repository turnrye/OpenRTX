/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * vp_beepSeries() against series shorter than its internal buffer. Each series
 * is a global of its own, so an AddressSanitizer build catches a read past its
 * terminator. The tests do not tick the player, which would start the host
 * beeper.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

#include "core/state.h"
#include "core/voicePrompts.h"

static const uint16_t SHORT_SERIES[] = { 440, 2, 880, 3, 0, 0 };
static const uint16_t EMPTY_SERIES[] = { 0, 0 };

TEST_CASE("Beep series reads only up to its terminator", "[vp][beep]")
{
    state.settings.vpLevel = vpBeep;

    vp_beepSeries(SHORT_SERIES);
    REQUIRE(vp_beepBusy());

    vp_stop();
    REQUIRE(vp_beepBusy() == false);
}

TEST_CASE("An empty beep series plays nothing", "[vp][beep]")
{
    state.settings.vpLevel = vpBeep;

    vp_beepSeries(EMPTY_SERIES);
    REQUIRE(vp_beepBusy() == false);

    vp_stop();
}
