/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The destination picker: what it offers for each mode, and how its keys
 * pick a destination. The emulator keypad has digits and arrows, so UP, DOWN
 * and the knob move through the suggestions.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#include "app/Navigator.hpp"
#include "app/ViewSlot.hpp"
#include "base/Event.hpp"
#include "views/DstPicker.hpp"
#include "views/UiMemory.hpp"
#include "widgets/Suggestions.hpp"
#include "core/settings.h"
#include "core/state.h"
#include "core/stations.h"
#include "interfaces/keyboard.h"
#include "rtx/rtx.h"

using namespace ortxui;

using Kind = Suggestions::Kind;

/**
 * Make a key press event.
 *
 * @param keys: keyboard bitmask.
 * @return the event.
 */
static Event press(uint32_t keys)
{
    Event e;
    e.kind = EvKind::Key;
    e.keys = keys;
    return e;
}

/**
 * Get the value of a shown suggestion.
 *
 * @param s: suggestions.
 * @param row: row.
 * @return the value, or "" past the last row.
 */
static const char *valueAt(const Suggestions &s, uint16_t row)
{
    const Suggestions::Entry *e = s.shown(row);
    return (e != nullptr) ? e->value : "";
}

/**
 * Note a station as heard.
 *
 * @param call: callsign or DMR ID.
 * @param carrier: enum stationCarrier.
 * @param now: time heard, in seconds.
 * @param text: its status text or alias.
 */
static void hear(const char *call, uint8_t carrier, uint32_t now,
                 const char *text)
{
    struct station *st = stations_update(call, carrier, now);
    REQUIRE(st != nullptr);
    strcpy(st->text, text);
}

/**
 * Start from the default settings and a station list holding, oldest first,
 * an M17 station, a DMR station and another M17 station.
 */
static void setup()
{
    state.settings = default_settings;
    state.channel.mode = OPMODE_FM;
    stations_terminate();
    REQUIRE(stations_init() == 0);
    hear("W1AW", STATION_CARRIER_M17, 100, "Hiram");
    hear("3100001", STATION_CARRIER_DMR, 200, "Alice");
    hear("N0CALL", STATION_CARRIER_M17, 300, "Bob");
}

TEST_CASE("M17 offers the known destinations, then the stations heard",
          "[ui][dstpicker]")
{
    setup();
    strcpy(state.settings.m17_dest, "KC1ABC");

    Suggestions s;
    DstPicker::suggest(s, OPMODE_M17);

    /* The destination set, broadcast, services, then newest station first;
     * the DMR station is not offered. */
    REQUIRE(s.rowCount() == 6);
    REQUIRE(strcmp(valueAt(s, 0), "KC1ABC") == 0);
    REQUIRE(strcmp(valueAt(s, 1), "ALL") == 0);
    REQUIRE(strcmp(valueAt(s, 2), "ECHO") == 0);
    REQUIRE(strcmp(valueAt(s, 3), "INFO") == 0);
    REQUIRE(strcmp(valueAt(s, 4), "N0CALL") == 0);
    REQUIRE(strcmp(s.shown(4)->label, "Bob") == 0);
    REQUIRE(strcmp(valueAt(s, 5), "W1AW") == 0);
    stations_terminate();
}

TEST_CASE("DMR offers the known talkgroups, then the stations heard",
          "[ui][dstpicker]")
{
    setup();
    state.settings.dmr_talkgroup = 91;

    Suggestions s;
    DstPicker::suggest(s, OPMODE_DMR);

    /* The talkgroup set, the default one, the all call, then the DMR
     * station as an individual ID; the M17 stations are not offered. */
    REQUIRE(s.rowCount() == 4);
    REQUIRE(strcmp(valueAt(s, 0), "91") == 0);
    REQUIRE(s.shown(0)->kind == Kind::Group);
    REQUIRE(strcmp(valueAt(s, 1), "9") == 0);
    REQUIRE(strcmp(valueAt(s, 2), "16777215") == 0);
    REQUIRE(strcmp(valueAt(s, 3), "3100001") == 0);
    REQUIRE(s.shown(3)->kind == Kind::Individual);
    REQUIRE(strcmp(s.shown(3)->label, "Alice") == 0);
    stations_terminate();
}

TEST_CASE("P25 offers the talkgroup set and the all call", "[ui][dstpicker]")
{
    setup();

    Suggestions s;
    DstPicker::suggest(s, OPMODE_P25);
    REQUIRE(s.rowCount() == 1);
    REQUIRE(strcmp(valueAt(s, 0), "65535") == 0);

    state.settings.p25_dstId = 1;
    DstPicker::suggest(s, OPMODE_P25);
    REQUIRE(s.rowCount() == 2);
    REQUIRE(strcmp(valueAt(s, 0), "1") == 0);
    stations_terminate();
}

TEST_CASE("A known destination heard as a station is offered once",
          "[ui][dstpicker]")
{
    setup();

    SECTION("M17: the station's text labels the known destination")
    {
        strcpy(state.settings.m17_dest, "N0CALL");
        Suggestions s;
        DstPicker::suggest(s, OPMODE_M17);
        REQUIRE(s.rowCount() == 5);
        REQUIRE(strcmp(valueAt(s, 0), "N0CALL") == 0);
        REQUIRE(strcmp(s.shown(0)->label, "Bob") == 0);
        REQUIRE(strcmp(valueAt(s, 4), "W1AW") == 0);
    }

    SECTION("DMR: an ID called privately")
    {
        state.settings.dmr_talkgroup = 3100001;
        state.settings.dmr_private_call = 1;
        Suggestions s;
        DstPicker::suggest(s, OPMODE_DMR);
        REQUIRE(s.rowCount() == 3);
        REQUIRE(strcmp(valueAt(s, 0), "3100001") == 0);
        REQUIRE(strcmp(s.shown(0)->label, "Alice") == 0);
    }

    SECTION("DMR: a talkgroup with a station's number is another target")
    {
        state.settings.dmr_talkgroup = 3100001;
        Suggestions s;
        DstPicker::suggest(s, OPMODE_DMR);
        REQUIRE(s.rowCount() == 4);
        REQUIRE(s.shown(0)->kind == Kind::Group);
        REQUIRE(s.shown(3)->kind == Kind::Individual);
    }
    stations_terminate();
}

TEST_CASE("Typed text keeps the destinations starting with it",
          "[ui][dstpicker]")
{
    setup();
    Suggestions s;
    DstPicker::suggest(s, OPMODE_M17);

    s.filter("N");
    REQUIRE(s.rowCount() == 1);
    REQUIRE(strcmp(valueAt(s, 0), "N0CALL") == 0);

    /* Part of an alias finds its station too. */
    s.filter("hir");
    REQUIRE(s.rowCount() == 1);
    REQUIRE(strcmp(valueAt(s, 0), "W1AW") == 0);
    stations_terminate();
}

TEST_CASE("The tuner's # opens the picker on the mode's destination",
          "[ui][dstpicker]")
{
    setup();
    state.channel.mode = OPMODE_M17;
    ViewSlot slot;
    Navigator nav(slot, uiMemory);
    uiMemory.lists.fill({ 0, 0 });
    nav.setRoot(ViewId::Tuner);

    nav.dispatch(press(KEY_HASH));
    REQUIRE(nav.active()->id() == ViewId::TextInput);

    /* 6 6 types N: only the station N0CALL starts with it. */
    nav.dispatch(press(KEY_6));
    nav.dispatch(press(KEY_6));
    REQUIRE(uiMemory.edit.suggest->rowCount() == 1);
    nav.dispatch(press(KEY_DOWN));
    REQUIRE(nav.dispatch(press(KEY_ENTER)));
    REQUIRE(nav.active()->id() == ViewId::Tuner);
    REQUIRE(strcmp(state.settings.m17_dest, "N0CALL") == 0);
    stations_terminate();
}
