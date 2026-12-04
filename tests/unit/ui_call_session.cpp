/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The UI driving the private call session: answering a call to us, the
 * settings and the emergency state that keep it from doing so, and ESC on
 * the home screen ending it.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <initializer_list>
#include <pthread.h>

extern "C" {
#include "core/call_session.h"
#include "core/event.h"
#include "core/input.h"
#include "core/settings.h"
#include "core/state.h"
#include "core/ui.h"
#include "interfaces/delays.h"
#include "interfaces/keyboard.h"
#include "rtx/rtx.h"
}

#include "views/TunerView.hpp"
#include "views/UiMemory.hpp"

static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER; ///< For rtx_init()

static constexpr freq_t FREQ = 446000000;        ///< Receive frequency
static constexpr const char *CALLER = "7654321"; ///< Station calling us
static constexpr const char *THIRD = "1112223";  ///< Another one

/**
 * Get the rtx status to play a received call into.
 *
 * @return the status the UI reads.
 */
static rtxStatus_t &status()
{
    return *const_cast<rtxStatus_t *>(rtx_getStatus());
}

/**
 * Run one UI tick.
 *
 * @return true if the tick asked for the radio configuration to be applied.
 */
static bool tick()
{
    bool sync = false;
    ui_updateFSM(&sync);
    return sync;
}

/**
 * Queue a key press and run one UI tick.
 *
 * @param keys: keys held, 0 for a release.
 */
static void pressKeys(uint32_t keys)
{
    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = keys;
    REQUIRE(ui_pushEvent(EVENT_KBD, msg.value));
    tick();
}

/**
 * Hear a private call to us, or its end.
 *
 * @param caller: its caller.
 * @param seq: its sequence number.
 * @param active: it is being received.
 */
static void hear(const char *caller, uint16_t seq, bool active)
{
    struct callRx &rx = status().callRx;
    strncpy(rx.peer, caller, sizeof(rx.peer) - 1);
    rx.seq = seq;
    rx.active = active ? 1 : 0;
}

/** Start on the home screen, on a P25 VFO, with no session and no call. */
static void setup()
{
    rtx_init(&rtxMutex);
    state.settings = default_settings;
    state.charge = 100; /* an empty battery shows the low-battery warning */
    state.tuner_mode = VFO;
    state.channel.mode = OPMODE_P25;
    state.channel.rx_frequency = FREQ;
    state.channel.tx_frequency = FREQ;
    memset(&state.call, 0, sizeof(state.call));
    memset(&status().callRx, 0, sizeof(status().callRx));
    ortxui::uiMemory.keypadLocked = false;
    ui_init();
    tick();
}

TEST_CASE("A private call to us begins a call session", "[ui][call]")
{
    setup();

    hear(CALLER, 1, true);
    REQUIRE(tick());
    REQUIRE(callSession_active(&state.call));
    REQUIRE(state.call.origin == CALL_ORIGIN_RECEIVED);
    REQUIRE(strcmp(state.call.peer, CALLER) == 0);

    SECTION("it outlasts the end of the over")
    {
        hear(CALLER, 1, false);
        REQUIRE_FALSE(tick());
        REQUIRE(callSession_active(&state.call));
    }

    SECTION("another station calling does not take it over")
    {
        hear(CALLER, 1, false);
        tick();
        hear(THIRD, 2, true);
        REQUIRE_FALSE(tick());
        REQUIRE(strcmp(state.call.peer, CALLER) == 0);
    }

    SECTION("turning the emergency state on ends it")
    {
        state.settings.p25_emergency = 1;
        REQUIRE(tick());
        REQUIRE_FALSE(callSession_active(&state.call));
    }

    SECTION("leaving the frequency ends it")
    {
        state.channel.rx_frequency = FREQ + 12500;
        REQUIRE(tick());
        REQUIRE_FALSE(callSession_active(&state.call));
    }
}

TEST_CASE("A private call to us is not answered when told not to", "[ui][call]")
{
    setup();

    SECTION("with auto-answer off")
    {
        state.settings.call_answer_off = 1;
    }

    SECTION("in the emergency state")
    {
        state.settings.p25_emergency = 1;
    }

    hear(CALLER, 1, true);
    REQUIRE_FALSE(tick());
    REQUIRE_FALSE(callSession_active(&state.call));
}

TEST_CASE("ESC on the home screen ends a call session", "[ui][call]")
{
    setup();
    callSession_begin(&state.call, OPMODE_P25, FREQ, CALLER,
                      CALL_ORIGIN_DIALLED, getTick());
    REQUIRE(tick());

    pressKeys(KEY_ESC);
    pressKeys(0);
    REQUIRE_FALSE(callSession_active(&state.call));
    REQUIRE(state.tuner_mode == VFO);

    /* Without a session ESC is back to switching to memory mode, which
     * an empty codeplug leaves in VFO mode. */
    pressKeys(KEY_ESC);
    pressKeys(0);
    REQUIRE_FALSE(callSession_active(&state.call));
}

TEST_CASE("The tuner shows a call session as a badge", "[ui][call]")
{
    setup();
    callSession_begin(&state.call, OPMODE_P25, FREQ, CALLER,
                      CALL_ORIGIN_DIALLED, getTick());

    ortxui::TunerState t;
    ortxui::TunerView::describe(0, state, RX, false, t);
    REQUIRE(t.badge);
    REQUIRE(strcmp(t.name, "PVT 7654321") == 0);

    SECTION("not on another mode")
    {
        state.channel.mode = OPMODE_DMR;
        ortxui::TunerState other;
        ortxui::TunerView::describe(0, state, RX, false, other);
        REQUIRE_FALSE(other.badge);
    }

    SECTION("nor once it ended")
    {
        callSession_end(&state.call);
        ortxui::TunerState ended;
        ortxui::TunerView::describe(0, state, RX, false, ended);
        REQUIRE_FALSE(ended.badge);
    }
}

/**
 * Press and release keys one after the other.
 *
 * @param keys: keys, pressed in turn.
 */
static void typeKeys(std::initializer_list<uint32_t> keys)
{
    for (uint32_t k : keys) {
        pressKeys(k);
        pressKeys(0);
    }
}

TEST_CASE("The destination picker starts a P25 private call", "[ui][call]")
{
    setup();
    state.settings.p25_srcId = 3106123;

    /* # opens the picker on the talkgroup; # again switches to a unit. */
    typeKeys({ KEY_HASH, KEY_HASH });
    REQUIRE(ortxui::uiMemory.edit.alt);
    typeKeys({ KEY_7, KEY_6, KEY_5, KEY_4, KEY_3, KEY_2, KEY_1, KEY_ENTER });
    REQUIRE(callSession_active(&state.call));
    REQUIRE(state.call.origin == CALL_ORIGIN_DIALLED);
    REQUIRE(strcmp(state.call.peer, CALLER) == 0);
    REQUIRE(state.settings.p25_dstId == default_settings.p25_dstId);

    SECTION("# # ENTER goes back to the talkgroup")
    {
        typeKeys({ KEY_HASH, KEY_HASH, KEY_ENTER });
        REQUIRE_FALSE(callSession_active(&state.call));
    }

    SECTION("our own unit ID is refused")
    {
        callSession_end(&state.call);
        typeKeys({ KEY_HASH, KEY_HASH, KEY_3, KEY_1, KEY_0, KEY_6, KEY_1, KEY_2,
                   KEY_3, KEY_ENTER });
        REQUIRE_FALSE(callSession_active(&state.call));
        typeKeys({ KEY_ESC });
    }
}
