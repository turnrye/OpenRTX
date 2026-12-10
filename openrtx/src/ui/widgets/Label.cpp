/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "widgets/Label.hpp"
#include "render/DrawCtx.hpp"

#include <algorithm>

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
    Rect box = bounds;
    if (filled && (bounds.w > 2 * FILL_PAD)) {
        /* The block spans the text and its padding, at most the box. */
        const uint16_t text = gfx_getTextWidth(textFont, labelText.str());
        const uint16_t w = std::min<uint16_t>(text + 2 * FILL_PAD, bounds.w);
        d.fillRect({ bounds.x, bounds.y, w, bounds.h }, fill);
        box.x = static_cast<int16_t>(box.x + FILL_PAD);
        box.w = static_cast<uint16_t>(box.w - 2 * FILL_PAD);
    }

    if (overflow == Overflow::Ellipsize)
        d.textInBoxEllipsized(box, textFont, align, color, labelText.str());
    else
        d.textInBox(box, textFont, align, color, labelText.str());
}

} // namespace ortxui
