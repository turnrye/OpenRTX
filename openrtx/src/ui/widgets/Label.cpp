/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "widgets/Label.hpp"
#include "render/DrawCtx.hpp"

namespace ortxui
{

Size Label::natural() const
{
    /* The full line height, so a centred label keeps its descenders. */
    return { gfx_getTextWidth(textFont, labelText.str()),
             gfx_getFontLineHeight(textFont) };
}

void Label::draw(DrawCtx &d)
{
    fontSize_t font = textFont;
    if ((overflow == Overflow::Shrink)
        && (gfx_getTextWidth(textFont, labelText.str()) > bounds.w))
        font = smallFont;

    if (overflow == Overflow::Clip)
        d.textInBox(bounds, font, align, color, labelText.str());
    else
        d.textInBoxEllipsized(bounds, font, align, color, labelText.str());
}

} // namespace ortxui
