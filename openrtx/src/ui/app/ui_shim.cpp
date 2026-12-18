/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * core/ui.h for the widget toolkit: decodes events into the active view,
 * repaints it when dirty and sends it to the display.
 */

#include "core/heard.h"
#include "core/ui.h"
#include "core/beeps.h"
#include "core/state.h"
#include "core/event.h"
#include "core/input.h"
#include "core/graphics.h"
#include "core/ui_stats.h"
#include "interfaces/delays.h"
#include "interfaces/display.h"
#include "interfaces/keyboard.h"
#include "interfaces/platform.h"
#include "core/voicePrompts.h"
#include "core/voicePromptUtils.h"
#include "rtx/rtx.h"
#include "hwconfig.h"

#include "base/Event.hpp"
#ifdef CONFIG_TOUCH
#include "base/Gesture.hpp"
#include "interfaces/touch.h"
#endif
#ifdef CONFIG_TEXT_KEYBOARD
#include "interfaces/text_keyboard.h"
#endif
#include "app/Navigator.hpp"
#include "views/UiMemory.hpp"
#include "render/DrawCtx.hpp"
#include "style/SemanticColor.hpp"
#include "views/LowBatteryScreen.hpp"
#include "views/TunerView.hpp"
#include "app/ViewSlot.hpp"
#include "views/VolumeOverlayView.hpp"

#include <algorithm>
#include <cstdint>

using namespace ortxui;

/** Event ring, pushed and popped with state_mutex held. */
static event_t evQueue[UI_EVENT_QUEUE_LEN];
static uint8_t evQueue_rdPos = 0; ///< Next event to pop
static uint8_t evQueue_wrPos = 0; ///< Next free slot
static bool statusQueued = false; ///< A status event is in the ring

/** Radio state the views draw from, copied under state_mutex. */
static state_t lastState;

/** Storage of the one live view. */
static ViewSlot viewSlot;

/** Screen stack over the live view. */
static Navigator nav(viewSlot, uiMemory);

/** Volume HUD, kept built as it draws over the screen without replacing it. */
static VolumeOverlayView volumeOverlay;

/** Backlight off after the display timer: nothing is drawn until a wake-up. */
static bool standby = false;

/** Tick of the last activity, for the display timer. */
static long long lastEventTick = 0;

static bool macroOpen = false;    ///< Macro menu open, by a held MONI key
static bool macroLatched = false; ///< Macro menu stays open on MONI release
static bool moniDown = false;     ///< MONI was held in the last key event

#ifdef CONFIG_TOUCH
/** Turns the touch panel state into taps, drags and swipes. */
static Gesture gesture;
#endif

#if !defined(PLATFORM_TTWRPLUS)
/** Low-battery warning, drawn instead of the active screen while shown. */
static LowBatteryScreen lowBattery;

/** The low-battery warning is shown. */
static bool lowBatteryShown = false;
#endif

/* A target whose volume knob shows the level itself turns the HUD off. */
#ifndef CONFIG_VOLUME_HUD
#define CONFIG_VOLUME_HUD 1
#endif

/** How long the volume HUD stays after the knob stops, in ms. */
static constexpr uint32_t VOLUME_HUD_MS = 500;

/* Backlight timer steps, in ms. */
static constexpr long long TIMER_STEP_S_MS = 5000;     ///< Per 5 s step
static constexpr long long TIMER_STEP_M_MS = 60000;    ///< Per 1 min step
static constexpr long long TIMER_STEP_15M_MS = 900000; ///< Per 15 min step
static constexpr long long TIMER_1H_MS = 3600000;      ///< One hour

static constexpr int16_t SPLASH_LOGO_RISE = 6; ///< Logo above middle, px
static constexpr int16_t SPLASH_CALL_RISE = 8; ///< Callsign above bottom, px

/** Keys that click at the Beep voice level. */
static constexpr uint32_t CLICK_KEYS = KBD_CHAR_MASK | KEY_ENTER | KEY_ESC
                                     | KEY_UP | KEY_DOWN;

/**
 * Draw the screen and send it to the display: in one go, or a band at a time
 * on targets drawing in bands, each band drawing everything and keeping what
 * lands in it. Only the rows to draw are cleared, drawn and sent; the others
 * are left as the display has them.
 *
 * @param paint: draws the screen content with the DrawCtx it is given.
 * @param top: first row to draw.
 * @param bottom: row after the last one to draw.
 */
template <typename Paint>
static void drawScreen(Paint paint, int16_t top = 0, int16_t bottom = INT16_MAX)
{
    for (uint16_t y = 0; y < GFX_SCREEN_HEIGHT; y += GFX_BAND_ROWS) {
        const int32_t first = std::max<int32_t>(y, top);
        const int32_t end =
            std::min<int32_t>({ static_cast<int32_t>(y) + GFX_BAND_ROWS, bottom,
                                static_cast<int32_t>(GFX_SCREEN_HEIGHT) });
        if (first >= end)
            continue;

        gfx_beginBand(y);
        const Rect rows = { 0, static_cast<int16_t>(first),
                            static_cast<uint16_t>(GFX_SCREEN_WIDTH),
                            static_cast<uint16_t>(end - first) };
        uiStats_begin(UI_STAGE_PAINT);
        DrawCtx d(rows);
        d.clearScreen(Sem::Background);
        paint(d);
        uiStats_end(UI_STAGE_PAINT, 0);
        uiStats_begin(UI_STAGE_FLUSH);
        gfx_renderRows(static_cast<uint16_t>(first),
                       static_cast<uint16_t>(end));
        uiStats_end(UI_STAGE_FLUSH, static_cast<uint16_t>(end - first));
    }
}

/**
 * Draw a screen's rows needing a repaint.
 *
 * @param screen: screen to draw.
 */
static void drawDirtyRows(Screen &screen)
{
    drawScreen([&](DrawCtx &d) { screen.paintTree(d); }, screen.dirtyTop(),
               screen.dirtyBottom());
}

/**
 * Blank the backlight and stop drawing until the next wake-up.
 */
static void enterStandby()
{
    if (standby)
        return;
    standby = true;
    display_setBacklightLevel(0);
}

/**
 * Refresh the idle timer and leave standby if in it.
 *
 * @param now: current tick.
 * @return true if this call left standby, so the waking key press only wakes.
 */
static bool exitStandby(long long now)
{
    lastEventTick = now;
    if (!standby)
        return false;
    standby = false;
    display_setBacklightLevel(state.settings.brightness);
    if (View *v = nav.active())
        v->screen().markAllDirty();
    return true;
}

/**
 * Check whether the backlight timeout has elapsed. C linkage for its unit
 * test.
 *
 * @param time_since_last_event: time since the last activity, in ms.
 * @return true if the display should enter standby now.
 */
extern "C" bool ui_checkStandby(long long time_since_last_event)
{
#ifdef CONFIG_SCREEN_HOST_BACKLIGHT
    /* The host of the screen dims and sleeps it by its own settings. */
    (void)time_since_last_event;
    return false;
#else
    if (standby)
        return false;

    switch (state.settings.display_timer) {
        case TIMER_OFF:
            return false;
        case TIMER_5S:
        case TIMER_10S:
        case TIMER_15S:
        case TIMER_20S:
        case TIMER_25S:
        case TIMER_30S:
            return time_since_last_event
                >= (TIMER_STEP_S_MS * state.settings.display_timer);
        case TIMER_1M:
        case TIMER_2M:
        case TIMER_3M:
        case TIMER_4M:
        case TIMER_5M:
            return time_since_last_event
                >= (TIMER_STEP_M_MS
                    * (state.settings.display_timer - (TIMER_1M - 1)));
        case TIMER_15M:
        case TIMER_30M:
        case TIMER_45M:
            return time_since_last_event
                >= (TIMER_STEP_15M_MS
                    * (state.settings.display_timer - (TIMER_15M - 1)));
        case TIMER_1H:
            return time_since_last_event >= TIMER_1H_MS;
    }

    return false;
#endif
}

#ifdef CONFIG_SCREEN_RESIZABLE
/**
 * Take the size the screen has now.
 *
 * @return true if it changed, and what shows must be laid out again.
 */
static bool followScreenSize()
{
    uint16_t width = 0;
    uint16_t height = 0;
    display_getSize(&width, &height);
    if ((width == GFX_SCREEN_WIDTH) && (height == GFX_SCREEN_HEIGHT))
        return false;

    gfx_setScreenSize(width, height);
    return true;
}
#endif

extern "C" void ui_init()
{
#ifdef CONFIG_SCREEN_RESIZABLE
    followScreenSize();
#endif

    evQueue_rdPos = 0;
    evQueue_wrPos = 0;
    statusQueued = false;
    lastState = state;

    volumeOverlay.build();
    nav.setRoot(ViewId::Tuner);

    /* The theme needs no applying: themeColor() reads it when drawing. */
    gfx_setFontCrisp(state.settings.crispText);

    standby = false;
    lastEventTick = getTick();
    macroOpen = false;
    macroLatched = false;
    moniDown = false;
#if !defined(PLATFORM_TTWRPLUS)
    lowBatteryShown = false;
#endif
}

extern "C" void ui_drawSplashScreen()
{
#ifdef CONFIG_SCREEN_RESIZABLE
    followScreenSize();
#endif

    const Point logo = { 0, static_cast<int16_t>((GFX_SCREEN_HEIGHT / 2)
                                                 - SPLASH_LOGO_RISE) };
    const Point call = { 0, static_cast<int16_t>(GFX_SCREEN_HEIGHT
                                                 - SPLASH_CALL_RISE) };
    /* The logo is drawn crisp in the accent colour, then the text setting is
     * put back for the screens after it. */
    gfx_setFontCrisp(true);
    drawScreen([&](DrawCtx &d) {
        d.text(logo, FONT_SIZE_12PT, TEXT_ALIGN_CENTER, Sem::Accent,
               "OPN\nRTX");
        d.text(call, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, Sem::OnSurface,
               state.settings.callsign);
    });
    gfx_setFontCrisp(state.settings.crispText);

    vp_announceSplashScreen();
}

extern "C" void ui_saveState()
{
    lastState = state;
}

/**
 * Close the macro menu and show the screen below it again.
 */
static void closeMacro()
{
    nav.closeModal();
    macroOpen = false;
    macroLatched = false;
}

#if !defined(PLATFORM_TTWRPLUS)
/**
 * Show the low-battery warning while the battery is empty and no emergency
 * use has been declared. Not while transmitting, as the PA load drops the
 * battery voltage.
 */
static void updateLowBattery()
{
    const bool empty = !state.emergency && !platform_getPttStatus()
                    && (state.charge == 0u);
    if (empty == lowBatteryShown)
        return;

    lowBatteryShown = empty;
    if (empty)
        lowBattery.markAllDirty();
    else if (View *v = nav.active())
        v->screen().markAllDirty();
}

/**
 * Handle an event while the low-battery warning shows: a key press declares
 * emergency use and goes back to the home screen.
 *
 * @param msg: key event.
 * @param now: current tick.
 */
static void lowBatteryKey(const kbd_msg_t &msg, long long now)
{
    if (msg.keys == 0u)
        return;

    exitStandby(now);
    state.emergency = true;
    lowBatteryShown = false;
    macroOpen = false;
    macroLatched = false;
    nav.setRoot(ViewId::Tuner);
}
#endif

/**
 * Check whether a key event keys or ends the FM 1750 Hz tone burst on the
 * home screen, which the keypad lock lets through.
 *
 * @param msg: key event.
 * @return true for the # press and the events while the tone plays.
 */
static bool isToneBurstKey(const kbd_msg_t &msg)
{
    if ((nav.activeId() != ViewId::Tuner) || (state.channel.mode != OPMODE_FM))
        return false;

    return (msg.keys == KEY_HASH) || state.tone_enabled;
}

/**
 * Check whether the home screen is shown with no menu or entry open on it.
 *
 * @return true if PTT may key up and F1 speaks the channel.
 */
static bool atHome()
{
    if (macroOpen || (nav.activeId() != ViewId::Tuner))
        return false;

    /* The slot holds the home screen while it tops the stack. */
    const TunerView *tuner = static_cast<const TunerView *>(viewSlot.view());
    return !tuner->freqEntryOpen();
}

/**
 * Speak on F1: a press replays the last prompt, a long press speaks the
 * channel summary on the home screen, of a tuner the radio follows, or the
 * GPS status on the GPS screen.
 *
 * @param msg: F1 key event.
 */
static void speakF1(const kbd_msg_t &msg)
{
    if (msg.repeat)
        return;

    if (msg.long_press && atHome() && TunerView::selectedLive()) {
        const uint16_t index = (state.tuner_mode == VFO) ?
                                   0 :
                                   (state.channel_index + 1);
        vp_announceChannelSummary(&state.channel, index, state.bank, vpAllInfo);
        return;
    }

#ifdef CONFIG_GPS
    if (msg.long_press && (nav.activeId() == ViewId::Gps)) {
        vp_announceGPSInfo(vpGPSAll);
        return;
    }
#endif

    vp_replayLastPrompt();
}

/**
 * Click a key press at the Beep voice level, where nothing else speaks it.
 *
 * @param msg: key event.
 */
static void clickKey(const kbd_msg_t &msg)
{
    if ((state.settings.vpLevel == vpBeep) && !macroOpen && !msg.repeat
        && ((msg.keys & CLICK_KEYS) != 0u))
        vp_beep(BEEP_KEY_GENERIC, SHORT_BEEP);
}

/**
 * Handle a key event before the active view: wake the display, dismiss the
 * volume HUD, replay a prompt on F1, apply the keypad lock and open or close
 * the macro menu.
 *
 * @param msg: key event.
 * @param now: current tick.
 * @return true if the active view handles the event.
 */
static bool filterKey(const kbd_msg_t &msg, long long now)
{
    const bool moni = ((msg.keys & KEY_MONI) != 0u);
    const bool moniPress = moni && !moniDown;
    moniDown = moni;

    /* A key press waking the display only wakes it, but MONI still opens the
     * macro menu. */
    const bool woke = exitStandby(now);
    if (woke && !moni)
        return false;

    /* Input acts on the screen under the volume HUD. */
    if (nav.overlay() == &volumeOverlay)
        nav.dismissOverlay();

    if (((msg.keys & KEY_F1) != 0u) && (state.settings.vpLevel > vpBeep)) {
        speakF1(msg);
        return false;
    }

    /* Keypad lock: while locked, ignore keys unless the macro menu is open or
     * MONI is pressed (so it can always be opened to unlock), except the FM
     * tone burst. */
    if (uiMemory.keypadLocked && !macroOpen && !moni && !isToneBurstKey(msg)) {
        clickKey(msg);
        return false;
    }

    /* Macro menu: a MONI press opens it and releasing MONI closes it. Held
     * long, it latches open (if enabled) until the next MONI press. Keys
     * pressed and released while MONI is held do neither. */
    if (moniPress && macroLatched) {
        closeMacro();
        vp_beep(BEEP_FUNCTION_LATCH_OFF, LONG_BEEP);
        return false;
    }
    if (moniPress && !macroOpen) {
        nav.openModal(ViewId::Macro);
        macroOpen = true;
    }
    if (moni && msg.long_press && macroOpen && !macroLatched
        && (state.settings.macroMenuLatch != 0u)) {
        macroLatched = true;
        vp_beep(BEEP_FUNCTION_LATCH_ON, LONG_BEEP);
    }
    if (!moni && macroOpen && !macroLatched) {
        closeMacro();
        return false; /* the release only closes the menu */
    }

#if defined(CONFIG_UI_NO_KEYBOARD)
    /* Without MONI, a long VOLDOWN press opens the macro menu latched. */
    if (!macroOpen && msg.long_press && ((msg.keys & KEY_VOLDOWN) != 0u)) {
        nav.openModal(ViewId::Macro);
        macroOpen = true;
        macroLatched = true;
        return false;
    }
#endif

    return true;
}

#ifdef CONFIG_TOUCH
/**
 * Read the touch panel and handle the gesture it completes, if any. A gesture
 * waking the display only wakes it, and the keypad lock and the low-battery
 * warning ignore gestures. The macro menu takes them even with the keypad
 * locked, as it is where the lock is released, and going back closes it.
 *
 * @param now: current tick.
 * @param sync_rtx: set when the radio configuration must be re-applied.
 * @return true if a gesture took this tick.
 */
static bool handleTouch(long long now, bool *sync_rtx)
{
    struct touchPoint point = { 0, 0 };
    const bool touched = touch_getPoint(&point);

    if (!touched && touch_cancelled())
        gesture.cancel();

    Event ev;
    if (!gesture.update(touched, { point.x, point.y }, ev))
        return false;

    uiStats_event();

    if (exitStandby(now))
        return true;

#if !defined(PLATFORM_TTWRPLUS)
    if (lowBatteryShown)
        return true;
#endif

    /* Input acts on the screen under the volume HUD. */
    if (nav.overlay() == &volumeOverlay)
        nav.dismissOverlay();

    if (uiMemory.keypadLocked && !macroOpen)
        return true;

    /* Views are written in terms of keys: a tap presses the key of what it
     * lands on. */
    if (ev.kind == EvKind::Tap) {
        const uint32_t keys = nav.active()->onTap(ev.pos);
        if (keys == 0u)
            return true;

        ev = Event();
        ev.kind = EvKind::Key;
        ev.keys = keys;
    }

    /* A tap or a swipe that presses a key clicks as the key does, and a
     * drag's knob step as the knob's keys do */
    kbd_msg_t click;
    click.value = 0;
    if (ev.kind == EvKind::Key)
        click.keys = ev.keys;
    else if (ev.kind == EvKind::Encoder)
        click.keys = (ev.encoder > 0) ? KEY_DOWN : KEY_UP;

    /* Going back from the macro menu closes it. */
    if (macroOpen && (ev.kind == EvKind::Key) && ((ev.keys & KEY_ESC) != 0u)) {
        closeMacro();
        clickKey(click);
        return true;
    }

    const ViewId shown = nav.activeId();
    if (nav.dispatch(ev))
        *sync_rtx = true;

    /* Going back from a screen beeps like reaching a first item. */
    if ((ev.kind == EvKind::Key) && ((ev.keys & KEY_ESC) != 0u)
        && (nav.activeId() != shown))
        vp_playMenuBeepIfNeeded(true);
    clickKey(click);
    return true;
}
#endif

#ifdef CONFIG_TEXT_KEYBOARD
/**
 * Show the text keyboard while the active view types, and hand the view what
 * was typed: a character to a text entry, and to a digit entry the keypad key
 * of a digit, with backspace as '*'. Enter is the ENTER key in both.
 *
 * @param sync_rtx: set when the radio configuration must be re-applied.
 * @return true if a typed character took this tick.
 */
static bool handleTextKeyboard(bool *sync_rtx)
{
    const View *v = nav.active();
    TextEntry entry = TextEntry::None;
    if ((v != nullptr) && !standby && !uiMemory.keypadLocked)
        entry = v->textEntry();

    textKbd_show(entry != TextEntry::None);
    if (entry == TextEntry::None)
        return false;

    const char c = textKbd_getChar();
    if (c == '\0')
        return false;

    Event ev;
    ev.kind = EvKind::Key;
    if (c == '\n') {
        ev.keys = KEY_ENTER;
    } else if (entry == TextEntry::Text) {
        ev.kind = EvKind::Char;
        ev.ch = c;
    } else if ((c >= '0') && (c <= '9')) {
        /* The digit keys are consecutive bits, from KEY_0. */
        ev.keys = static_cast<uint32_t>(KEY_0) << (c - '0');
    } else if (c == '\b') {
        ev.keys = KEY_STAR;
    } else {
        return true;
    }

    if (nav.dispatch(ev))
        *sync_rtx = true;
    return true;
}
#endif

/**
 * Handle one UI tick: wake-keeping, the volume HUD, and at most one queued
 * event.
 *
 * @param now: current tick.
 * @param sync_rtx: set when the radio configuration must be re-applied.
 */
/**
 * Note the call the selected receiver hears in the list of stations heard.
 *
 * @param now: current time, in ms.
 */
static void noteCallHeard(long long now)
{
    uint8_t receiver = 0;
#ifdef CONFIG_DUAL_RX
    receiver = state.selected;
#endif
    struct callInfo call;
    callInfo_fromStatus(rtx_getStatus(), receiver, &call);
    heard_update(&call, static_cast<uint32_t>(now / 1000));
}

static void handleTick(long long now, bool *sync_rtx)
{
    /* RF and the volume knob keep the display awake; checked every tick, as
     * a volume change comes with a status event. */
    if ((rtx_getStatus()->opStatus == TX) || rtx_rxSquelchOpen()
        || (state.volume != lastState.volume))
        exitStandby(now);

    /* Turning the volume knob shows the volume HUD, except over the macro
     * menu. */
    if (CONFIG_VOLUME_HUD && (state.volume != lastState.volume) && !macroOpen)
        nav.presentOverlay(&volumeOverlay, now, VOLUME_HUD_MS);

    nav.tickOverlay(now);

#ifdef CONFIG_SCREEN_RESIZABLE
    /* A screen that changed size is laid out again as it stands. */
    if (followScreenSize()) {
        gfx_clearScreen();
        nav.relayout();
    }
#endif

    /* Keying up closes a latched macro menu, so PTT is not left blocked. */
    if (macroLatched && platform_getPttStatus())
        closeMacro();

#if !defined(PLATFORM_TTWRPLUS)
    updateLowBattery();
#endif

    noteCallHeard(now);

#ifdef CONFIG_TOUCH
    if (handleTouch(now, sync_rtx))
        return;
#endif

#ifdef CONFIG_TEXT_KEYBOARD
    if (handleTextKeyboard(sync_rtx)) {
        lastEventTick = now;
        return;
    }
#endif

    if (evQueue_rdPos != evQueue_wrPos) {
        const event_t raw = evQueue[evQueue_rdPos];
        evQueue_rdPos =
            static_cast<uint8_t>((evQueue_rdPos + 1) % UI_EVENT_QUEUE_LEN);
        if (raw.type == EVENT_STATUS)
            statusQueued = false;

        kbd_msg_t msg;
        msg.value = raw.payload;
        const bool key = (raw.type == EVENT_KBD);
#if !defined(PLATFORM_TTWRPLUS)
        if (key && lowBatteryShown) {
            lowBatteryKey(msg, now);
            return;
        }
#endif
        if (key)
            uiStats_event();
        if (key && !filterKey(msg, now))
            return;

        /* A view that changed the radio configuration asks for a resync. */
        const ViewId shown = nav.activeId();
        const Event ev = Event::decode(static_cast<uint8_t>(raw.type),
                                       raw.payload);
        if (nav.dispatch(ev))
            *sync_rtx = true;

        if (key) {
            /* Going back from a screen beeps like reaching a first item. */
            if (((msg.keys & KEY_ESC) != 0u) && (nav.activeId() != shown))
                vp_playMenuBeepIfNeeded(true);
            clickKey(msg);
        }
        return;
    }

    /* No event this tick: blank the backlight once the idle timer elapses. */
    if (ui_checkStandby(now - lastEventTick))
        enterStandby();
}

/**
 * Allow transmitting only from the home screen with a tuner the radio follows
 * selected, so a PTT press in a menu or editor, or on a placeholder tuner,
 * never keys up.
 *
 * @param sync_rtx: set when the gate changes, so the rtx thread applies it.
 */
static void updatePttGate(bool *sync_rtx)
{
    const bool disable = !atHome() || !TunerView::selectedLive();
    if (disable != state.pttDisable) {
        state.pttDisable = disable;
        *sync_rtx = true;
    }
}

extern "C" void ui_updateFSM(bool *sync_rtx)
{
    uiStats_begin(UI_STAGE_INPUT);
    handleTick(getTick(), sync_rtx);
    updatePttGate(sync_rtx);
    uiStats_end(UI_STAGE_INPUT, 0);
}

extern "C" void ui_updateGUI()
{
    if (standby)
        return;

#if !defined(PLATFORM_TTWRPLUS)
    if (lowBatteryShown) {
        if (lowBattery.dirty()) {
            drawDirtyRows(lowBattery);
            lowBattery.clearDirty();
        }
        return;
    }
#endif

    View *view = nav.active();
    if (view == nullptr)
        return;

    uiStats_begin(UI_STAGE_SYNC);
    view->syncFromState(lastState);
    uiStats_end(UI_STAGE_SYNC, 0);

    Screen &screen = view->screen();
    if (!screen.dirty())
        return;

    drawDirtyRows(screen);
    screen.clearDirty();
}

extern "C" bool ui_pushEvent(const uint8_t type, const uint32_t data)
{
    /* A status event carries no data, so one in the ring is enough; more
     * would fill it while the UI runs behind and drop key presses. */
    if ((type == EVENT_STATUS) && statusQueued)
        return true;

    const uint8_t newWrPos =
        static_cast<uint8_t>((evQueue_wrPos + 1) % UI_EVENT_QUEUE_LEN);
    if (newWrPos == evQueue_rdPos)
        return false;

    event_t event;
    event.value = 0;
    event.type = type;
    event.payload = data;
    evQueue[evQueue_wrPos] = event;
    evQueue_wrPos = newWrPos;
    if (type == EVENT_STATUS)
        statusQueued = true;
    return true;
}

extern "C" void ui_terminate()
{
}
