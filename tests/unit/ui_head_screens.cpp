/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The digital mode screens as the ID-5100 head draws them: 320x128
 * monochrome, two tuners side by side, every digital mode. Built with the
 * display stubbed, so the frames land here; with UI_SHOTS set to a
 * directory, each screen is written there as a raw framebuffer (.fb), the
 * layout the head's framebuffer has.
 */

#include <catch2/catch_test_macros.hpp>
#include <pthread.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" {
#include "core/graphics.h"
#include "core/heard.h"
#include "core/settings.h"
#include "core/state.h"
#include "core/ui.h"
#include "interfaces/cps_io.h"
#include "interfaces/display.h"
#include "interfaces/keyboard.h"
#include "rtx/rtx.h"
}

#include "app/ViewSlot.hpp"
#include "base/Event.hpp"
#include "base/UiFormat.hpp"
#include "render/DrawCtx.hpp"
#include "views/TunerView.hpp"
#include "views/UiMemory.hpp"

using namespace ortxui;

static constexpr size_t SCREEN_BYTES = CONFIG_SCREEN_WIDTH
                                     * CONFIG_SCREEN_HEIGHT / 8;
static uint8_t screen[SCREEN_BYTES]; ///< What the display shows

static pthread_mutex_t rtxMutex = PTHREAD_MUTEX_INITIALIZER; ///< rtx_init()

static constexpr freq_t VHF = 145500000;    ///< A simplex frequency
static constexpr freq_t UHF_RX = 442100000; ///< A repeater output
static constexpr freq_t UHF_TX = 447100000; ///< Its input

void display_init()
{
}

void display_terminate()
{
}

void display_renderRows(uint8_t startRow, uint8_t endRow, void *fb)
{
    const size_t row = CONFIG_SCREEN_WIDTH / 8;
    memcpy(&screen[startRow * row], &static_cast<uint8_t *>(fb)[startRow * row],
           (endRow - startRow) * row);
}

void display_render(void *fb)
{
    memcpy(screen, fb, SCREEN_BYTES);
}

void display_setContrast(uint8_t contrast)
{
    (void)contrast;
}

void display_setBacklightLevel(uint8_t level)
{
    (void)level;
}

extern "C" bool sdlDisplay_bandsPending()
{
    return false;
}

extern "C" void sdlDisplay_takeBands(void *pixels)
{
    (void)pixels;
}

/**
 * Keep the screen shown, when UI_SHOTS names a directory.
 *
 * @param name: file name, without extension.
 */
static void shot(const char *name)
{
    const char *dir = getenv("UI_SHOTS");
    if (dir == nullptr)
        return;

    const std::string path = std::string(dir) + "/" + name + ".fb";
    FILE *f = fopen(path.c_str(), "wb");
    REQUIRE(f != nullptr);
    fwrite(screen, 1, sizeof(screen), f);
    fclose(f);
}

/**
 * Paint a whole view, as the UI does after a screen change.
 *
 * @param v: view.
 */
static void paint(View *v)
{
    gfx_beginBand(0);
    const Rect all = { 0, 0, CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT };
    DrawCtx d(all);
    d.clearScreen(Sem::Background);
    v->syncFromState(state);
    v->screen().paintTree(d);
    gfx_render();
}

/**
 * Count the dark pixels of the screen.
 *
 * @return how many there are.
 */
static unsigned inked()
{
    unsigned n = 0;
    for (uint8_t b : screen)
        n += static_cast<unsigned>(__builtin_popcount(b));
    return n;
}

/**
 * Get the rtx status, to play what the radio receives.
 *
 * @return the status the UI reads.
 */
static rtxStatus_t &rtxStatus()
{
    return *const_cast<rtxStatus_t *>(rtx_getStatus());
}

/**
 * Press keys on a view built alone.
 *
 * @param v: view.
 * @param keys: key mask.
 */
static void press(View *v, uint32_t keys)
{
    Event e;
    e.kind = EvKind::Key;
    e.keys = keys;
    v->onEvent(e);
}

/** Put the radio on a DMR repeater and a D-STAR simplex channel. */
static void twoModes()
{
    rtx_init(&rtxMutex);
    memset(&rtxStatus(), 0, sizeof(rtxStatus_t));
    state.settings = default_settings;
    strcpy(state.settings.callsign, "N0RYE");
    state.settings.dmr_id = 3112345;
    state.settings.dmr_talkgroup = 3100;
    state.charge = 100;
    state.channel = cps_getDefaultChannel();
    state.channel.mode = OPMODE_DMR;
    state.channel.rx_frequency = UHF_RX;
    state.channel.tx_frequency = UHF_TX;
    state.tuner_mode = VFO;
    state.alt.channel = state.channel;
    state.alt.channel.mode = OPMODE_DSTAR;
    state.alt.channel.rx_frequency = VHF;
    state.alt.channel.tx_frequency = VHF;
    state.alt.tuner_mode = VFO;
    state.selected = 0;
    state.dualRx = true;
    state.pttDisable = false;
    uiMemory.keypadLocked = false;
    uiMemory.selectedTuner = 0;
    ui_init();

    bool sync = false;
    ui_updateFSM(&sync);
    ui_saveState();
    ui_updateGUI();
}

/** Refresh the running UI from the state. */
static void redraw()
{
    bool sync = false;
    ui_updateFSM(&sync);
    ui_saveState();
    ui_updateGUI();
}

TEST_CASE("Head: the mode cycle runs through every digital mode", "[ui][head]")
{
    REQUIRE(nextMode(OPMODE_FM) == OPMODE_M17);
    REQUIRE(nextMode(OPMODE_M17) == OPMODE_DMR);
    REQUIRE(nextMode(OPMODE_DMR) == OPMODE_P25);
    REQUIRE(nextMode(OPMODE_P25) == OPMODE_DSTAR);
    REQUIRE(nextMode(OPMODE_DSTAR) == OPMODE_FM);
    REQUIRE(strcmp(modeLabel(OPMODE_DSTAR).str(), "D-STAR") == 0);
}

TEST_CASE("Head: tuner cards show what each mode calls", "[ui][head]")
{
    twoModes();
    shot("tuner_dmr_dstar");
    REQUIRE(inked() > 0);

    TunerState a;
    TunerView::describe(0, state, rtxStatus(), false, a);
    REQUIRE(strcmp(a.mode, "DMR") == 0);
    REQUIRE(strcmp(a.name, "TG3100") == 0);
    REQUIRE(strcmp(a.detailTag, "TS") == 0);
    REQUIRE(strcmp(a.detail, "2 CC1") == 0);

    TunerState b;
    TunerView::describe(1, state, rtxStatus(), false, b);
    REQUIRE(strcmp(b.mode, "D-STAR") == 0);
    REQUIRE(strcmp(b.name, "@CQCQCQ") == 0);
    REQUIRE(strcmp(b.detailTag, "DIR") == 0);

    /* A private DMR call is to an ID */
    state.settings.dmr_private_call = 1;
    TunerView::describe(0, state, rtxStatus(), false, a);
    REQUIRE(strcmp(a.name, "ID3100") == 0);
}

TEST_CASE("Head: a DMR call heard shows on its tuner and in Last Heard",
          "[ui][head]")
{
    twoModes();
    heard_clear();

    rtxStatus_t &rs = rtxStatus();
    rs.opMode = OPMODE_DMR;
    rs.opStatus = RX;
    rs.dmrLcValid = 1;
    rs.dmrRxSrcId = 3138207;
    rs.dmrRxDstId = 91;
    rs.dmrRxGroupCall = 1;
    rs.dmrRxColorCode = 1;
    redraw();
    shot("tuner_dmr_call");

    TunerState a;
    TunerView::describe(0, state, rs, true, a);
    REQUIRE(strcmp(a.name, "3138207>TG91") == 0);

    REQUIRE(heard_count() == 1);
    REQUIRE(heard_get(0)->srcId == 3138207);

    /* Calling the station back from Last Heard makes a private call */
    rs.dmrLcValid = 0;
    redraw();
    ViewSlot slot;
    View *v = slot.build(ViewId::Heard);
    paint(v);
    shot("last_heard");
    /* # keeps the station in the contacts, a new codeplug here */
    char cps[] = "ui_head_screens.rtxc";
    REQUIRE(cps_create(cps) == 0);
    REQUIRE(cps_open(cps) == 0);
    contact_t ct;
    uint16_t contacts = 0;
    while (cps_readContact(&ct, contacts) == 0)
        contacts++;
    press(v, KEY_HASH);
    REQUIRE(cps_readContact(&ct, contacts) == 0);
    REQUIRE(strcmp(ct.name, "3138207") == 0);
    REQUIRE(ct.mode == OPMODE_DMR);
    REQUIRE(ct.info.dmr.id == 3138207);
    cps_close();
    remove(cps);

    press(v, KEY_ENTER);
    REQUIRE(state.settings.dmr_talkgroup == 3138207);
    REQUIRE(state.settings.dmr_private_call == 1);
    REQUIRE(state.channel.mode == OPMODE_DMR);
}

TEST_CASE("Head: P25 and D-STAR calls heard", "[ui][head]")
{
    twoModes();
    heard_clear();
    state.channel.mode = OPMODE_P25;
    state.channel.tx_frequency = state.channel.rx_frequency;

    rtxStatus_t &rs = rtxStatus();
    rs.opMode = OPMODE_P25;
    rs.opStatus = RX;
    rs.lsfOk = true;
    rs.P25_SrcId = 1234567;
    rs.P25_DstId = 100;
    rs.p25RxGroupCall = 1;
    rs.p25RxNac = 0x293;
    redraw();
    shot("tuner_p25_call");

    TunerState a;
    TunerView::describe(0, state, rs, true, a);
    REQUIRE(strcmp(a.name, "1234567>TG100") == 0);
    REQUIRE(strcmp(a.detailTag, "NAC") == 0);
    REQUIRE(strcmp(a.detail, "293") == 0);

    rs.p25RxEmergency = 1;
    TunerView::describe(0, state, rs, true, a);
    REQUIRE(strcmp(a.name, "EMRG 1234567>TG100") == 0);

    /* D-STAR on the selected tuner, through a repeater */
    state.channel.mode = OPMODE_DSTAR;
    strcpy(state.settings.dstar_rpt1, "W4BS   B");
    strcpy(state.settings.dstar_rpt2, "W4BS   G");
    memset(&rs, 0, sizeof(rs));
    rs.opMode = OPMODE_DSTAR;
    rs.opStatus = RX;
    rs.lsfOk = true;
    strcpy(rs.dstarRxMy, "KJ4OVA");
    strcpy(rs.dstarRxUr, "CQCQCQ");
    strcpy(rs.dstarRxRpt1, "W4BS   B");
    strcpy(rs.dstarRxRpt2, "W4BS   G");
    redraw();
    shot("tuner_dstar_call");

    TunerView::describe(0, state, rs, true, a);
    REQUIRE(strcmp(a.name, "KJ4OVA>CQCQCQ") == 0);
    REQUIRE(strcmp(a.detailTag, "RPT") == 0);
    REQUIRE(strcmp(a.detail, "B") == 0);

    strcpy(rs.dstarRxText, "Hello from Memphis");
    TunerView::describe(0, state, rs, true, a);
    REQUIRE(strcmp(a.name, "KJ4OVA: Hello from Memphis") == 0);
    redraw();
    shot("tuner_dstar_message");
}

TEST_CASE("Head: DMR, P25 and D-STAR settings screens", "[ui][head]")
{
    twoModes();
    ViewSlot slot;

    View *v = slot.build(ViewId::Dmr);
    paint(v);
    shot("settings_dmr");
    REQUIRE(inked() > 0);

    /* The talkgroup is typed on the keypad */
    press(v, KEY_DOWN);
    press(v, KEY_ENTER);
    for (const char *c = "\b\b\b\b\b\b\b\b91"; *c != '\0'; c++)
        press(v, (*c == '\b') ? KEY_LEFT : (1u << (*c - '0')));
    press(v, KEY_ENTER);

    v = slot.build(ViewId::P25);
    paint(v);
    shot("settings_p25");
    REQUIRE(inked() > 0);

    v = slot.build(ViewId::Dstar);
    paint(v);
    shot("settings_dstar");
    REQUIRE(inked() > 0);
}

TEST_CASE("Head: D-STAR route switches between direct and a repeater",
          "[ui][head]")
{
    twoModes();
    ViewSlot slot;

    /* A repeater typed in RPT1 brings its gateway */
    strcpy(state.settings.dstar_rpt1, "w4bs b");
    View *v = slot.build(ViewId::Dstar);
    REQUIRE(strcmp(state.settings.dstar_rpt1, "W4BS   B") == 0);
    REQUIRE(strcmp(state.settings.dstar_rpt2, "W4BS   G") == 0);
    paint(v);
    shot("settings_dstar_repeater");

    /* Route is the third row: a step goes direct, another comes back */
    press(v, KEY_DOWN);
    press(v, KEY_DOWN);
    press(v, KEY_ENTER);
    press(v, KEY_UP);
    REQUIRE(strcmp(state.settings.dstar_rpt1, "DIRECT") == 0);
    REQUIRE(strcmp(state.settings.dstar_rpt2, "DIRECT") == 0);
    press(v, KEY_UP);
    REQUIRE(strcmp(state.settings.dstar_rpt1, "W4BS   B") == 0);
    REQUIRE(strcmp(state.settings.dstar_rpt2, "W4BS   G") == 0);

    /* A gateway of the user's own stays until RPT1 is edited */
    strcpy(state.settings.dstar_rpt2, "W4BS   A");
    v = slot.build(ViewId::Dstar);
    REQUIRE(strcmp(state.settings.dstar_rpt2, "W4BS   A") == 0);

    /* RPT1 is the fourth row: a repeater typed there brings its gateway */
    press(v, KEY_DOWN);
    press(v, KEY_DOWN);
    press(v, KEY_DOWN);
    press(v, KEY_ENTER);
    strcpy(state.settings.dstar_rpt1, "KJ4OVA C");
    v = slot.build(ViewId::Dstar);
    REQUIRE(strcmp(state.settings.dstar_rpt2, "KJ4OVA G") == 0);
}

TEST_CASE("Head: DMR and P25 go direct and back to the repeater", "[ui][head]")
{
    twoModes();
    ViewSlot slot;

    /* Access is the fifth DMR row */
    View *v = slot.build(ViewId::Dmr);
    for (int i = 0; i < 4; i++)
        press(v, KEY_DOWN);
    press(v, KEY_ENTER);
    press(v, KEY_UP);
    REQUIRE(state.channel.tx_frequency == UHF_RX);
    paint(v);
    shot("settings_dmr_direct");

    TunerState a;
    TunerView::describe(0, state, rtxStatus(), false, a);
    REQUIRE(strcmp(a.detailTag, "DIR") == 0);
    REQUIRE(strcmp(a.detail, "CC1") == 0);

    press(v, KEY_UP);
    REQUIRE(state.channel.tx_frequency == UHF_TX);

    /* Without a repeater input to go back to, direct stays */
    state.channel.tx_frequency = state.channel.rx_frequency;
    uiMemory.repeaterShift = 0;
    press(v, KEY_UP);
    REQUIRE(state.channel.tx_frequency == UHF_RX);
}

TEST_CASE("Head: the macro menu's mode tile", "[ui][head]")
{
    twoModes();
    state.channel.mode = OPMODE_P25;
    ViewSlot slot;
    View *v = slot.build(ViewId::Macro);
    paint(v);
    shot("macro_mode_p25");
    REQUIRE(inked() > 0);
}
