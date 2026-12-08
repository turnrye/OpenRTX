/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/LowBatteryScreen.hpp"
#include "base/UiText.hpp"
#include "render/DrawCtx.hpp"
#include "widgets/BatteryIcon.hpp"
#include "hwconfig.h"

namespace ortxui
{

/** Charge the battery glyph shows. */
static constexpr uint8_t CHARGE_SHOWN = 10;

/** Step from the first prompt line to the second. */
static constexpr int16_t PROMPT_STEP = 16;

/** Font of the prompt. */
static constexpr fontSize_t PROMPT_FONT = FONT_SIZE_6PT;

void LowBatteryScreen::draw(DrawCtx &d)
{
    const int16_t w = GFX_SCREEN_WIDTH;
    const int16_t h = GFX_SCREEN_HEIGHT;

    /* The first prompt line sits two thirds down the screen. */
    const int16_t PROMPT_Y = static_cast<int16_t>(h * 2 / 3);
    const Rect battery = { static_cast<int16_t>(w / 4),
                           static_cast<int16_t>(h / 8),
                           static_cast<uint16_t>(w / 2),
                           static_cast<uint16_t>(h / 3) };
    BatteryIcon::paint(d, battery, CHARGE_SHOWN);

    d.text({ 0, PROMPT_Y }, PROMPT_FONT, TEXT_ALIGN_CENTER, Sem::OnSurface,
           STR(forEmergencyUse).str());
    d.text({ 0, static_cast<int16_t>(PROMPT_Y + PROMPT_STEP) }, PROMPT_FONT,
           TEXT_ALIGN_CENTER, Sem::OnSurface, STR(pressAnyButton).str());
}

} // namespace ortxui
