/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "widgets/TopBar.hpp"
#include "base/Layout.hpp"
#include "core/graphics.h"
#include "core/messages.h"
#include "interfaces/keyboard.h"
#include "render/DrawCtx.hpp"
#include "style/Symbols.hpp"
#include "widgets/BatteryIcon.hpp"

#include <cstdio>
#include <cstring>

namespace ortxui
{

/** Left-slot glyphs, indexed by locked (bit 0) and unread messages (bit 1). */
static constexpr const char *LEFT_GLYPHS[] = {
    "",
    SYMBOL_LOCK,
    SYMBOL_ENVELOPE,
    SYMBOL_LOCK SYMBOL_ENVELOPE,
};

/** Whether the bar is laid out for the regular screen. */
static constexpr bool REGULAR = (sizeClass() >= SizeClass::Regular);

/** Whether the bar is laid out for the large screen, in a larger font. */
static constexpr bool LARGE = (sizeClass() >= SizeClass::Large);

static constexpr int16_t PAD_X = 4; ///< Inset of the slots from the bar ends
static constexpr int16_t GAP = 4;   ///< Gap between slots

/** Width of the left slot; fixed, so it balances the right one. */
static constexpr int16_t LOCK_W = LARGE ? 36 : (REGULAR ? 28 : 22);

/** Width of the navigation icon slot. */
static constexpr int16_t NAV_W = LARGE ? 14 : (REGULAR ? 12 : 10);

/** The widest battery percentage, which sizes its slot. */
static constexpr char FULL_CHARGE[] = "100%";

/** Bar height. */
static constexpr int16_t BAR_H = LARGE ? 22 : (REGULAR ? 16 : 12);

static constexpr int16_t ICON_W = REGULAR ? 16 : 12; ///< Battery icon slot

/** Text font of the bar. */
static constexpr fontSize_t FONT = LARGE ? FONT_SIZE_8PT : FONT_SIZE_6PT;

/**
 * Paint a text in its box, clipped to it.
 *
 * @param d: drawing context.
 * @param box: text box.
 * @param align: horizontal alignment.
 * @param color: text colour.
 * @param text: text.
 * @param ellipsize: end a text too wide for the box with an ellipsis.
 */
static void paintText(DrawCtx &d, const Rect &box, textAlign_t align, Sem color,
                      const char *text, bool ellipsize = false)
{
    const bool clip = !box.empty();
    if (clip)
        d.pushClip(box);
    if (ellipsize)
        d.textInBoxEllipsized(box, FONT, align, color, text);
    else
        d.textInBox(box, FONT, align, color, text);
    if (clip)
        d.popClip();
}

TopBar::TopBar()
{
    setBasis(BAR_H);
}

void TopBar::reset(const UiText &title)
{
    titleText = title;
    hasTitle = !titleText.empty();
    minute = NO_MINUTE;
    charge = NO_CHARGE;
    shownGlyphs = 0;
    iconShown = state.settings.showBatteryIcon;
    navIcon = NavIcon::None;
    actionText = UiText();
}

void TopBar::setAction(const UiText &action)
{
    if (strcmp(action.str(), actionText.str()) == 0)
        return;

    actionText = action;
    onLayout();
    invalidate();
}

void TopBar::setNavIcon(NavIcon icon)
{
    if (icon == navIcon)
        return;

    navIcon = icon;
    onLayout();
    invalidate();
}

int16_t TopBar::navWidth() const
{
    return (navIcon == NavIcon::None) ? 0 : (NAV_W + GAP);
}

uint32_t TopBar::navKey(const Point &p) const
{
    /* The icon is small: the tap may land anywhere left of the title. */
    const Rect target = { bounds.x, bounds.y,
                          static_cast<uint16_t>(PAD_X + navWidth() + LOCK_W),
                          bounds.h };
    if ((navIcon != NavIcon::None) && contains(target, p))
        return (navIcon == NavIcon::Back) ? KEY_ESC : KEY_ENTER;

    /* The action is tapped anywhere right of the title. */
    const int16_t actionW = static_cast<int16_t>(rightWidth() + GAP + PAD_X);
    const Rect action = { static_cast<int16_t>(bounds.right() - actionW),
                          bounds.y, static_cast<uint16_t>(actionW), bounds.h };
    if (!actionText.empty() && contains(action, p))
        return KEY_ENTER;

    return 0u;
}

void TopBar::drawNavIcon(DrawCtx &d, const Rect &box) const
{
    const int16_t midY = static_cast<int16_t>(box.y + box.h / 2);
    const int16_t left = box.x;
    const int16_t right = box.right();
    const int16_t reach = static_cast<int16_t>(box.w / 3);

    if (navIcon == NavIcon::Menu) {
        /* Three bars. */
        for (int16_t dy = -reach; dy <= reach;
             dy = static_cast<int16_t>(dy + reach)) {
            const int16_t y = static_cast<int16_t>(midY + dy);
            d.line({ left, y }, { right, y }, Sem::OnSurface);
        }
        return;
    }

    /* An arrow pointing left: the shaft, then the head. */
    d.line({ left, midY }, { right, midY }, Sem::OnSurface);
    d.lineAA({ left, midY },
             { static_cast<int16_t>(left + reach),
               static_cast<int16_t>(midY - reach) },
             Sem::OnSurface);
    d.lineAA({ left, midY },
             { static_cast<int16_t>(left + reach),
               static_cast<int16_t>(midY + reach) },
             Sem::OnSurface);
}

const char *TopBar::middleText(char *clock) const
{
    if (hasTitle)
        return titleText.str();

    clock[0] = '\0';
    if (minute != NO_MINUTE)
        sniprintf(clock, CLOCK_SIZE, "%02u:%02u", static_cast<unsigned>(hour),
                  static_cast<unsigned>(minute));
    return clock;
}

int16_t TopBar::rightWidth() const
{
    if (!actionText.empty())
        return static_cast<int16_t>(gfx_getTextWidth(FONT, actionText.str()));

    if (iconShown)
        return ICON_W;

    return static_cast<int16_t>(gfx_getTextWidth(FONT, FULL_CHARGE));
}

void TopBar::update(const state_t &s, bool locked)
{
    /* The clock occupies the centre only when the screen has no title. */
    if (!hasTitle && (s.time.minute != minute)) {
        hour = s.time.hour;
        minute = static_cast<int8_t>(s.time.minute);
        invalidate();
    }

    if (s.charge != charge) {
        charge = s.charge;
        invalidate();
    }

    /* Battery: percentage or icon, per settings.showBatteryIcon. */
    const bool showIcon = s.settings.showBatteryIcon;
    const bool relayout = (showIcon != iconShown);
    iconShown = showIcon;

#ifdef CONFIG_MESSAGES
    const bool unread = (messages_countUnread() > 0);
#else
    const bool unread = false;
#endif
    const uint8_t glyphs = (locked ? 1u : 0u) | (unread ? 2u : 0u);
    if (glyphs != shownGlyphs) {
        /* The slot has a fixed width, so the glyphs swap without a relayout. */
        shownGlyphs = glyphs;
        invalidate();
    }

    if (relayout) {
        onLayout();
        invalidate();
    }
}

void TopBar::onLayout()
{
    /* A padded row: the left and right slots at their fixed widths, the
     * centre taking the rest. A bar with no room keeps the slots it had. */
    const int cw = static_cast<int>(bounds.w) - 2 * PAD_X;
    const int ch = static_cast<int>(bounds.h);
    if ((cw <= 0) || (ch <= 0))
        return;

    const int middle = cw - navWidth() - LOCK_W - rightWidth() - 2 * GAP;
    middleW = static_cast<uint16_t>((middle > 0) ? middle : 0);

    /* The text slots are centred at their line height. */
    const int lineH = gfx_getFontLineHeight(FONT);
    textH = static_cast<uint8_t>((lineH < ch) ? lineH : ch);
}

void TopBar::draw(DrawCtx &d)
{
    d.fillRect(bounds, Sem::Surface);

    const int16_t textY = static_cast<int16_t>(
        bounds.y + (static_cast<int>(bounds.h) - textH) / 2);
    int16_t x = static_cast<int16_t>(bounds.x + PAD_X);

    if (navIcon != NavIcon::None) {
        drawNavIcon(d, { x, bounds.y, static_cast<uint16_t>(NAV_W), bounds.h });
        x = static_cast<int16_t>(x + navWidth());
    }

    paintText(d, { x, textY, static_cast<uint16_t>(LOCK_W), textH },
              TEXT_ALIGN_LEFT, Sem::Accent, LEFT_GLYPHS[shownGlyphs]);

    /* A text too wide for the centre also takes the left slot when that shows
     * no glyph, and ellipsizes if it still does not fit. */
    char clock[CLOCK_SIZE];
    const char *middle = middleText(clock);
    Rect box = { static_cast<int16_t>(x + LOCK_W + GAP), textY, middleW,
                 textH };
    if ((shownGlyphs == 0) && (gfx_getTextWidth(FONT, middle) > middleW)) {
        box.x = x;
        box.w = static_cast<uint16_t>(middleW + LOCK_W + GAP);
    }
    paintText(d, box, TEXT_ALIGN_CENTER, Sem::OnSurface, middle, true);
    x = static_cast<int16_t>(x + LOCK_W + GAP + middleW + GAP);

    if (!actionText.empty()) {
        paintText(d, { x, textY, static_cast<uint16_t>(rightWidth()), textH },
                  TEXT_ALIGN_RIGHT, Sem::Accent, actionText.str());
    } else if (!iconShown) {
        char pct[8] = "";
        if (charge != NO_CHARGE)
            sniprintf(pct, sizeof(pct), "%u%%", charge);
        paintText(d, { x, textY, static_cast<uint16_t>(rightWidth()), textH },
                  TEXT_ALIGN_RIGHT, Sem::OnSurface, pct);
    } else {
        /* The icon is centred across the bar at its own height. */
        const Size icon = BatteryIcon::size();
        const uint16_t iconH = (icon.h < bounds.h) ? icon.h : bounds.h;
        const Rect box = {
            x, static_cast<int16_t>(bounds.y + (bounds.h - iconH) / 2),
            static_cast<uint16_t>(ICON_W), iconH
        };
        const bool clip = !box.empty();
        if (clip)
            d.pushClip(box);
        BatteryIcon::paint(d, box, charge);
        if (clip)
            d.popClip();
    }
}

} // namespace ortxui
