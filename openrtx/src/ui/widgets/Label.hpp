/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_LABEL_HPP
#define ORTX_UI_LABEL_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "base/Object.hpp"
#include "base/UiText.hpp"
#include "core/graphics.h"
#include "style/SemanticColor.hpp"

namespace ortxui
{

/**
 * A single-line text label drawn within its layout-assigned area. The text is
 * measured and placed relative to the box (horizontally per `align`, vertically
 * centred), so a layout container positions the label just by sizing its area.
 */
class Label : public Object
{
public:
    /** Constructor. */
    Label() = default;

    /** Destructor. */
    ~Label() = default;

    /** How text wider than the label's box is handled. */
    enum class Overflow : uint8_t {
        Clip,      ///< Cut at the box edge
        Ellipsize, ///< Truncated to fit, with a trailing ellipsis
    };

    /**
     * Set the text; plain text is borrowed, not copied.
     *
     * @param t: text.
     */
    void setText(const UiText &t)
    {
        labelText = t;
    }

    /**
     * Get the text.
     *
     * @return the text.
     */
    const UiText &text() const
    {
        return labelText;
    }

    /** Set the text colour role. */
    void setColor(Sem c)
    {
        color = c;
    }

    /** Set the text font. */
    void setFont(fontSize_t f)
    {
        textFont = f;
    }

    /** Get the font the text is drawn in. */
    fontSize_t font() const
    {
        return textFont;
    }

    /** Set the horizontal alignment in the box. */
    void setAlign(textAlign_t a)
    {
        align = a;
    }

    /** Set how text wider than the box is handled. */
    void setOverflow(Overflow o)
    {
        overflow = o;
    }

    /**
     * Draw the text on a block of colour as wide as the text, a badge: for
     * left-aligned text.
     *
     * @param on: draw the block.
     * @param c: its colour role.
     */
    void setFill(bool on, Sem c = Sem::Primary)
    {
        filled = on;
        fill = c;
    }

    /** Get the text's width by the font's line height. */
    Size natural() const override;

    /** Paint the text in the box. */
    void draw(DrawCtx &d) override;

private:
    /// Space between the edge of a fill and the text, in pixels.
    static constexpr uint16_t FILL_PAD = 2;

    UiText labelText;                    ///< Text shown
    Sem color = Sem::OnSurface;          ///< Text colour role
    Sem fill = Sem::Primary;             ///< Fill colour role
    fontSize_t textFont = FONT_SIZE_8PT; ///< Text font
    textAlign_t align = TEXT_ALIGN_LEFT; ///< Horizontal alignment
    Overflow overflow = Overflow::Clip;  ///< Handling of wide text
    bool filled = false;                 ///< The text is on a fill
};

} // namespace ortxui

#endif /* ORTX_UI_LABEL_HPP */
