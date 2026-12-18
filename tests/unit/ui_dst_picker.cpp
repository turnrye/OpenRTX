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
#include "base/UiFormat.hpp"
#include "widgets/Suggestions.hpp"
#include "core/settings.h"
#include "core/state.h"
#include "core/heard.h"
#include "interfaces/cps_io.h"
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
 * Make a knob step event.
 *
 * @param step: +1 or -1.
 * @return the event.
 */
static Event knob(int8_t step)
{
    Event e;
    e.kind = EvKind::Encoder;
    e.encoder = step;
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
 * Note a station as heard, as the UI does from the rtx status.
 * @param mode: OPMODE_M17, OPMODE_DMR or OPMODE_DSTAR.
 * @param call: callsign, or DMR ID in decimal.
 * @param now: time heard, in seconds.
 * @param via: D-STAR RPT1, or nullptr.
 */
static void hear(uint8_t mode, const char *call, uint32_t now,
                 const char *via = nullptr)
{
    rtxStatus_t st;
    memset(&st, 0, sizeof(st));
    st.opMode = mode;
    st.lsfOk = true;
    if (mode == OPMODE_M17) {
        strcpy(st.M17_src, call);
    } else if (mode == OPMODE_DSTAR) {
        strcpy(st.dstarRxMy, call);
        strcpy(st.dstarRxUr, "CQCQCQ");
        if (via != nullptr)
            strcpy(st.dstarRxRpt1, via);
    } else {
        st.dmrRxSrcId = parseId(call, 10, UINT32_MAX);
        st.dmrRxDstId = 91;
        st.dmrRxGroupCall = 1;
        st.dmrLcValid = 1;
    }
    heard_update(&st, now);

    /* The call ends, so the next one starts anew. */
    st.lsfOk = false;
    st.dmrLcValid = 0;
    heard_update(&st, now);
}

/**
 * Start from the default settings, no codeplug, and a list of stations
 * heard holding, oldest first, an M17 station, a DMR station and another
 * M17 station.
 */
static void setup()
{
    state.settings = default_settings;
    state.channel.mode = OPMODE_FM;
    state.channel.m17_dest[0] = '\0';
    heard_clear();
    hear(OPMODE_M17, "W1AW", 100);
    hear(OPMODE_DMR, "3100001", 200);
    hear(OPMODE_M17, "N0CALL", 300);
}

/** An APRS-like source registered by a feature, for the source tests. */
static void aprsSuggest(Suggestions &s, uint8_t mode, DstPicker::Field field)
{
    if ((mode == OPMODE_FM) && (field == DstPicker::Field::Recipient))
        s.add("KC4APR-9", "APRS", Suggestions::Kind::Plain);
}

static const DstPicker::Source APRS_SOURCE = { aprsSuggest };

TEST_CASE("M17 offers the known destinations, then the stations heard",
          "[ui][dstpicker]")
{
    setup();
    strcpy(state.channel.m17_dest, "KC1ABC");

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
    REQUIRE(strcmp(valueAt(s, 5), "W1AW") == 0);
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
}

TEST_CASE("P25 offers the talkgroup set and the all call", "[ui][dstpicker]")
{
    setup();
    state.settings.p25_dstId = 100;

    Suggestions s;
    DstPicker::suggest(s, OPMODE_P25);
    REQUIRE(s.rowCount() == 2);
    REQUIRE(strcmp(valueAt(s, 0), "100") == 0);
    REQUIRE(strcmp(valueAt(s, 1), "65535") == 0);
}

TEST_CASE("D-STAR offers UR, CQCQCQ, the gateway commands, the stations",
          "[ui][dstpicker]")
{
    setup();
    hear(OPMODE_DSTAR, "KJ4OVA", 400, "W4BS   B");
    strcpy(state.settings.dstar_ur, "W1AW");

    Suggestions s;
    DstPicker::suggest(s, OPMODE_DSTAR);
    REQUIRE(s.rowCount() == 6);
    REQUIRE(strcmp(valueAt(s, 0), "W1AW") == 0);
    REQUIRE(strcmp(valueAt(s, 1), "CQCQCQ") == 0);
    REQUIRE(strcmp(valueAt(s, 2), "       U") == 0);
    REQUIRE(strcmp(valueAt(s, 5), "KJ4OVA") == 0);
}

TEST_CASE("A D-STAR repeater field offers DIRECT and the repeaters heard",
          "[ui][dstpicker]")
{
    setup();
    hear(OPMODE_DSTAR, "KJ4OVA", 400, "W4BS   B");
    hear(OPMODE_DSTAR, "N4MEM", 500, "DIRECT");
    strcpy(state.settings.dstar_rpt1, "DIRECT");

    REQUIRE(DstPicker::openCallsign(STR(dstarRpt1), state.settings.dstar_rpt1,
                                    sizeof(state.settings.dstar_rpt1),
                                    OPMODE_DSTAR, DstPicker::Field::Repeater));
    const Suggestions &s = *uiMemory.edit.suggest;
    REQUIRE(s.rowCount() == 2);
    REQUIRE(strcmp(valueAt(s, 0), "DIRECT") == 0);
    REQUIRE(strcmp(valueAt(s, 1), "W4BS   B") == 0);
    REQUIRE(strcmp(s.shown(1)->label, "KJ4OVA") == 0);
    uiMemory.closeEdit();
}

TEST_CASE("A source a feature registers is offered after the picker's own",
          "[ui][dstpicker]")
{
    setup();
    state.channel.mode = OPMODE_FM;
    REQUIRE(DstPicker::addSource(&APRS_SOURCE));
    REQUIRE(uiMemory.openDraft(nullptr, false));
    REQUIRE(DstPicker::openRecipient());

    const Suggestions &s = *uiMemory.edit.suggest;
    REQUIRE(s.rowCount() == 1);
    REQUIRE(strcmp(valueAt(s, 0), "KC4APR-9") == 0);
    uiMemory.closeEdit();
    uiMemory.closeDraft();
}

TEST_CASE("A known destination heard as a station is offered once",
          "[ui][dstpicker]")
{
    setup();

    SECTION("M17")
    {
        strcpy(state.channel.m17_dest, "N0CALL");
        Suggestions s;
        DstPicker::suggest(s, OPMODE_M17);
        REQUIRE(s.rowCount() == 5);
        REQUIRE(strcmp(valueAt(s, 0), "N0CALL") == 0);
        REQUIRE(strcmp(valueAt(s, 4), "W1AW") == 0);
    }

    SECTION("DMR: an ID called privately")
    {
        state.settings.dmr_talkgroup = 3100001;
        state.settings.dmr_private_call = 1;
        Suggestions s;
        DstPicker::suggest(s, OPMODE_DMR);
        REQUIRE(s.rowCount() == 3);
        REQUIRE(strcmp(valueAt(s, 2), "3100001") == 0);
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
}

/**
 * Open Settings > DMR over the tuner and the picker on its talkgroup.
 *
 * @param nav: navigator.
 */
static void openDmrPicker(Navigator &nav)
{
    nav.setRoot(ViewId::Tuner);
    uiMemory.lists.fill({ 0, 0 });
    nav.openModal(ViewId::Dmr);
    nav.dispatch(press(KEY_DOWN)); /* Talkgroup */
    nav.dispatch(press(KEY_ENTER));
    REQUIRE(nav.active()->id() == ViewId::TextInput);
}

TEST_CASE("The DMR talkgroup is typed as before", "[ui][dstpicker]")
{
    setup();
    ViewSlot slot;
    Navigator nav(slot, uiMemory);
    uiMemory.lists.fill({ 0, 0 });
    openDmrPicker(nav);

    /* The field holds 9: 9 retypes it, 1 adds a digit. */
    nav.dispatch(press(KEY_9));
    nav.dispatch(press(KEY_1));
    REQUIRE(nav.dispatch(press(KEY_ENTER)));
    REQUIRE(nav.active()->id() == ViewId::Dmr);
    REQUIRE(state.settings.dmr_talkgroup == 91);
    REQUIRE(state.settings.dmr_private_call == 0);
}

TEST_CASE("Escape leaves the DMR talkgroup unchanged", "[ui][dstpicker]")
{
    setup();
    ViewSlot slot;
    Navigator nav(slot, uiMemory);
    uiMemory.lists.fill({ 0, 0 });
    openDmrPicker(nav);

    nav.dispatch(press(KEY_DOWN));
    nav.dispatch(press(KEY_3));
    nav.dispatch(press(KEY_ESC));
    REQUIRE(nav.active()->id() == ViewId::Dmr);
    REQUIRE(state.settings.dmr_talkgroup == 9);
}

TEST_CASE("A talkgroup scrolled to is the one picked", "[ui][dstpicker]")
{
    setup();
    ViewSlot slot;
    Navigator nav(slot, uiMemory);
    uiMemory.lists.fill({ 0, 0 });
    openDmrPicker(nav);

    /* Rows: TG9, TG16777215. */
    SECTION("DOWN selects the rows in turn, stopping at the last")
    {
        for (int i = 0; i < 4; i++)
            nav.dispatch(press(KEY_DOWN));
        nav.dispatch(press(KEY_ENTER));
        REQUIRE(state.settings.dmr_talkgroup == 16777215);
        REQUIRE(state.settings.dmr_private_call == 0);
    }

    SECTION("The knob moves the selection as DOWN and UP do")
    {
        nav.dispatch(knob(+1));
        nav.dispatch(knob(+1));
        nav.dispatch(knob(-1));
        nav.dispatch(press(KEY_ENTER));
        REQUIRE(state.settings.dmr_talkgroup == 9);
    }

    SECTION("UP above the first row selects the text typed again")
    {
        nav.dispatch(press(KEY_3));
        nav.dispatch(press(KEY_DOWN));
        nav.dispatch(press(KEY_UP));
        nav.dispatch(press(KEY_ENTER));
        REQUIRE(state.settings.dmr_talkgroup == 3);
        REQUIRE(state.settings.dmr_private_call == 0);
    }
}

TEST_CASE("# switches the DMR picker to a private call and back",
          "[ui][dstpicker]")
{
    setup();
    ViewSlot slot;
    Navigator nav(slot, uiMemory);
    uiMemory.lists.fill({ 0, 0 });
    openDmrPicker(nav);

    /* A private call offers the stations heard */
    nav.dispatch(press(KEY_HASH));
    REQUIRE(uiMemory.edit.alt);
    REQUIRE(uiMemory.edit.suggest->rowCount() == 1);
    REQUIRE(strcmp(valueAt(*uiMemory.edit.suggest, 0), "3100001") == 0);
    nav.dispatch(press(KEY_DOWN));
    nav.dispatch(press(KEY_ENTER));
    REQUIRE(state.settings.dmr_talkgroup == 3100001);
    REQUIRE(state.settings.dmr_private_call == 1);

    /* Reopened on the private call: # back to a talkgroup, typed */
    REQUIRE(nav.active()->id() == ViewId::Dmr);
    openDmrPicker(nav);
    REQUIRE(uiMemory.edit.alt);
    nav.dispatch(press(KEY_HASH));
    REQUIRE_FALSE(uiMemory.edit.alt);
    nav.dispatch(press(KEY_3));
    nav.dispatch(press(KEY_1));
    nav.dispatch(press(KEY_ENTER));
    REQUIRE(state.settings.dmr_talkgroup == 31);
    REQUIRE(state.settings.dmr_private_call == 0);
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
    REQUIRE(strcmp(state.channel.m17_dest, "N0CALL") == 0);
}

TEST_CASE("A DMR talkgroup picked as a recipient is a group address",
          "[ui][dstpicker]")
{
    setup();
    state.channel.mode = OPMODE_DMR;
    ViewSlot slot;
    Navigator nav(slot, uiMemory);
    uiMemory.lists.fill({ 0, 0 });
    nav.setRoot(ViewId::Tuner);

    REQUIRE(uiMemory.openDraft(nullptr, false));
    REQUIRE(DstPicker::openRecipient());
    nav.openModal(ViewId::TextInput);

    nav.dispatch(press(KEY_DOWN));
    nav.dispatch(press(KEY_ENTER));
    REQUIRE(strcmp(uiMemory.draft->recipient, "#9") == 0);

    REQUIRE(DstPicker::openRecipient());
    nav.openModal(ViewId::TextInput);
    nav.dispatch(press(KEY_DOWN));
    nav.dispatch(press(KEY_DOWN));
    nav.dispatch(press(KEY_DOWN));
    nav.dispatch(press(KEY_ENTER));
    REQUIRE(strcmp(uiMemory.draft->recipient, "3100001") == 0);

    uiMemory.closeDraft();
}
