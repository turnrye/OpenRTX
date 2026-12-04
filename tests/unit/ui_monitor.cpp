/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The monitor switch: MONI held past a long press monitors until it is
 * released, alongside the macro menu it opens.
 */

#include <catch2/catch_test_macros.hpp>

#include <pthread.h>

extern "C" {
#include "core/event.h"
#include "core/input.h"
#include "core/settings.h"
#include "core/state.h"
#include "core/ui.h"
#include "interfaces/keyboard.h"
#include "rtx/rtx.h"
}

#include "views/UiMemory.hpp"

static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER; ///< For rtx_init()

/**
 * Queue a keyboard event and run one UI tick.
 *
 * @param keys: keys held, 0 for a release.
 * @param longPress: report the keys as held past the long-press timeout.
 */
static void pressKeys(uint32_t keys, bool longPress = false)
{
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = keys;
    msg.long_press = longPress ? 1 : 0;
    REQUIRE(ui_pushEvent(EVENT_KBD, msg.value));

    bool sync = false;
    ui_updateFSM(&sync);
}

TEST_CASE("MONI held long monitors until released", "[ui][monitor]")
{
    rtx_init(&rtxMutex);
    state.settings = default_settings;
    state.charge = 100; /* an empty battery shows the low-battery warning */
    ortxui::uiMemory.keypadLocked = false;
    ui_init();
    rtx_setMonitor(false);

    SECTION("a short press does not monitor")
    {
        pressKeys(KEY_MONI);
        REQUIRE_FALSE(rtx_monitorActive());

        pressKeys(0);
        REQUIRE_FALSE(rtx_monitorActive());
    }

    SECTION("a long press monitors while MONI stays down")
    {
        pressKeys(KEY_MONI);
        pressKeys(KEY_MONI, true);
        REQUIRE(rtx_monitorActive());

        /* Other keys pressed in the macro menu leave it on. */
        pressKeys(KEY_MONI | KEY_1);
        pressKeys(KEY_MONI);
        REQUIRE(rtx_monitorActive());

        pressKeys(0);
        REQUIRE_FALSE(rtx_monitorActive());
    }

    SECTION("a latched macro menu does not keep monitoring")
    {
        state.settings.macroMenuLatch = 1;
        pressKeys(KEY_MONI);
        pressKeys(KEY_MONI, true);
        REQUIRE(rtx_monitorActive());

        pressKeys(0);
        REQUIRE_FALSE(rtx_monitorActive());

        /* The next MONI press closes the menu. */
        pressKeys(KEY_MONI);
        pressKeys(0);
    }

    SECTION("the keypad lock lets the monitor through")
    {
        ortxui::uiMemory.keypadLocked = true;
        pressKeys(KEY_MONI);
        pressKeys(KEY_MONI, true);
        REQUIRE(rtx_monitorActive());

        pressKeys(0);
        REQUIRE_FALSE(rtx_monitorActive());
        ortxui::uiMemory.keypadLocked = false;
    }
}
