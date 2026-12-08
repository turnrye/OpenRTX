/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/View.hpp"
#include "base/Event.hpp"
#include "base/Keypad.hpp"
#include "views/UiMemory.hpp"
#include "widgets/List.hpp"
#include "widgets/TopBar.hpp"
#include "interfaces/keyboard.h"
#include "core/voicePrompts.h"
#include "core/voicePromptUtils.h"
#include "hwconfig.h"

namespace ortxui
{

/** One top bar serves every screen, since only one view exists at a time. */
static TopBar sharedTopBar;

Rect View::screenArea()
{
    return { 0, 0, static_cast<uint16_t>(GFX_SCREEN_WIDTH),
             static_cast<uint16_t>(GFX_SCREEN_HEIGHT) };
}

TopBar &View::topBar()
{
    return sharedTopBar;
}

TopBar &View::useTopBar(const UiText &title)
{
    sharedTopBar.reset(title);
    hasTopBar = true;
    return sharedTopBar;
}

void View::syncFromState(const state_t &s)
{
    if (!hasTopBar)
        return;

    if (hasTouchPanel())
        sharedTopBar.setAction(action());
    sharedTopBar.update(s, uiMemory.keypadLocked);
}

void View::announce()
{
    const UiText title = hasTopBar ? sharedTopBar.title() : UiText();
    if (const List *l = list())
        l->announceSelection(title);
    else
        vpSay(title);
}

void View::vpSay(const UiText &text)
{
    if ((state.settings.vpLevel < vpLow) || text.empty())
        return;

    vp_flush();
    text.announce(vp_getVoiceLevelQueueFlags());
    vp_play();
}

NavIntent View::onEvent(const Event &e)
{
    if ((e.kind == EvKind::Key) && ((e.keys & KEY_ESC) != 0u))
        return NavIntent::pop();

    screen().dispatch(e);
    return NavIntent::none();
}

uint32_t View::onTap(const Point &p)
{
    if (hasTopBar) {
        const uint32_t nav = sharedTopBar.navKey(p);
        if (nav != 0u)
            return nav;
    }

    return screen().tap(p) ? KEY_ENTER : 0u;
}

void View::setCanGoBack(bool back)
{
    if (!hasTopBar || !hasTouchPanel())
        return;

    sharedTopBar.setNavIcon(back ? TopBar::NavIcon::Back :
                                   TopBar::NavIcon::Menu);
}

} // namespace ortxui
