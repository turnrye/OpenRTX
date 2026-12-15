/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>

extern "C" {
#include "core/cps.h"
#include "core/vfo.h"
}
#include "interfaces/nvmem.h"

static constexpr uint32_t DEV = 0;
static constexpr uint32_t PART = 1;

static channel_t tuned(const uint32_t hz)
{
    channel_t c = cps_getDefaultChannel();
    c.rx_frequency = hz;
    c.tx_frequency = hz;
    return c;
}

TEST_CASE("VFO saved back to what was loaded is written", "[vfo]")
{
    setenv("XDG_STATE_HOME", "/tmp/openrtx_vfo_test", 1);
    nvm_init();

    channel_t vfo = tuned(146520000);
    REQUIRE(vfo_save(&vfo) == 0);
    vfo_init(DEV, PART);
    REQUIRE(vfo_load(&vfo) == 0);

    // Away from what was loaded, then back to it before the next load
    channel_t other = tuned(446000000);
    REQUIRE(vfo_save(&other) == 0);
    REQUIRE(vfo_save(&vfo) == 0);

    channel_t loaded;
    vfo_init(DEV, PART);
    REQUIRE(vfo_load(&loaded) == 0);
    REQUIRE(loaded.rx_frequency == 146520000);
    nvm_terminate();
}
