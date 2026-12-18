/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/MenuView.hpp"
#include "base/Event.hpp"
#include "base/UiFormat.hpp"
#include "core/utils.h"
#include "interfaces/keyboard.h"
#include "hwconfig.h"

namespace ortxui
{

/** Rows of the main menu; a screen the target lacks has no row. */
static constexpr MenuRow MAIN_MENU[] = {
    { STR(banks), ViewId::Banks },
    { STR(channels), ViewId::Channels },
    { STR(contacts), ViewId::Contacts },
    { STR(lastHeard), ViewId::Heard },
#ifdef CONFIG_GPS
    { STR(gps), ViewId::Gps },
#endif
#ifdef CONFIG_MESSAGES
    { STR(messages), ViewId::Messages },
#endif
#if defined(CONFIG_APRS) && defined(CONFIG_MESSAGES)
    { STR(aprs), ViewId::Aprs },
#endif
    { STR(settings), ViewId::SettingsMenu },
    { STR(info), ViewId::Info },
    { STR(about), ViewId::About },
};

/** Rows of the settings menu; a screen the target lacks has no row. */
static constexpr MenuRow SETTINGS_MENU[] = {
    { STR(display), ViewId::Display },
#ifdef CONFIG_RTC
    { STR(timeAndDate), ViewId::TimeDate },
#endif
#ifdef CONFIG_GPS
    { STR(gps), ViewId::GpsSettings },
#endif
    { STR(radio), ViewId::Radio },
#ifdef CONFIG_M17
    { STR(m17), ViewId::M17 },
#endif
#ifdef CONFIG_DMR
    { STR(dmr), ViewId::Dmr },
#endif
#ifdef CONFIG_P25
    { STR(p25), ViewId::P25 },
#endif
#ifdef CONFIG_DSTAR
    { STR(dstar), ViewId::Dstar },
#endif
#if defined(CONFIG_APRS) && defined(CONFIG_MESSAGES)
    { STR(aprs), ViewId::AprsSettings },
#endif
    { STR(fm), ViewId::Fm },
    { STR(accessibility), ViewId::Accessibility },
    { STR(defaultSettings), ViewId::Defaults },
#ifdef CONFIG_BOOTLOADER_ENTRY
    { STR(enterBootloader), ViewId::EnterBootloader },
#endif
};

static_assert(ARRAY_SIZE(MAIN_MENU) <= MenuView::ROWS_MAX, "main menu rows");
static_assert(ARRAY_SIZE(SETTINGS_MENU) <= MenuView::ROWS_MAX,
              "settings menu rows");

/**
 * Tell whether a menu row shows: the settings of an operating mode show
 * only while the radio runs the mode.
 *
 * @param target: screen the row opens.
 * @return true if it shows.
 */
static bool rowShown(ViewId target)
{
    switch (target) {
        case ViewId::M17:
            return modeAvailable(OPMODE_M17);
        case ViewId::Dmr:
            return modeAvailable(OPMODE_DMR);
        case ViewId::P25:
            return modeAvailable(OPMODE_P25);
        case ViewId::Dstar:
            return modeAvailable(OPMODE_DSTAR);
#ifdef CONFIG_APRS
        case ViewId::Aprs:
        case ViewId::AprsSettings:
            return modeAvailable(OPMODE_APRS);
#ifndef CONFIG_M17_SMS
        /* APRS is the only source of messages here */
        case ViewId::Messages:
            return modeAvailable(OPMODE_APRS);
#endif
#endif
        default:
            return true;
    }
}

void MenuView::build()
{
    const bool settings = (id() == ViewId::SettingsMenu);
    rows = settings ? SETTINGS_MENU : MAIN_MENU;
    const size_t n = settings ? ARRAY_SIZE(SETTINGS_MENU) :
                                ARRAY_SIZE(MAIN_MENU);
    count = 0;
    for (size_t i = 0; i < n; i++) {
        if (rowShown(rows[i].target))
            shown[count++] = static_cast<uint8_t>(i);
    }

    root.setArea(screenArea());
    root.setAxis(Axis::Column);

    /* The list of plain label rows fills the space below the top bar. */
    TopBar &bar = useTopBar(settings ? STR(settings) : STR(menu));
    listBox.setContentPad(1);
    listBox.setModel(this);
    listBox.setFlag(FlagFocusable, true);
    listBox.setGrow(1);

    root.addChild(&bar);
    root.addChild(&listBox);
    tree.addChild(&root);
    root.onLayout();
    tree.focusFirst();
    tree.markAllDirty();
}

void MenuView::rowAt(uint16_t index, ListItem &out) const
{
    out.label = rows[shown[index]].label;
}

NavIntent MenuView::onEvent(const Event &e)
{
    if (e.kind == EvKind::Key) {
        if ((e.keys & KEY_ESC) != 0u)
            return NavIntent::pop();

        if ((e.keys & KEY_ENTER) != 0u)
            return NavIntent::push(rows[shown[listBox.selected()]].target);
    }

    /* Encoder / UP / DOWN reach the focused List and move the selection. */
    tree.dispatch(e);
    return NavIntent::none();
}

} // namespace ortxui
