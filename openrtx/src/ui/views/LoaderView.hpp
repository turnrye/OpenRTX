/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_LOADERVIEW_HPP
#define ORTX_UI_LOADERVIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "views/View.hpp"
#include "layout/Flex.hpp"
#include "widgets/Label.hpp"
#include "widgets/TopBar.hpp"

namespace ortxui
{

/**
 * The Settings > Restart into Loader screen: a two-step confirmation that
 * makes the radio reset into its firmware update loader, ready to be
 * reflashed over its data jack. ENTER arms the confirmation, a second ENTER
 * sends the request and the radio restarts; ESC cancels at any point.
 * Only the ID-5100's head shows the row; other targets keep the id but
 * cannot build the screen.
 */
class LoaderView : public View
{
public:
    /** Constructor. */
    LoaderView() = default;

    /** Destructor. */
    ~LoaderView() = default;

    /** Build the widget tree. */
    void build() override;

    /** Speak the prompt shown. */
    void announce() override;

    /** Arm, request or cancel. */
    NavIntent onEvent(const Event &e) override;

    /** ENTER confirms, then restarts into the loader. */
    UiText action() const override
    {
        return armed ? STR(reset) : STR(ok);
    }

    /** The view's widget-tree root. */
    Screen &screen() override
    {
        return tree;
    }

private:
    /** Show the prompt and hint of the current step. */
    void updateText();

    Screen tree;        ///< Widget-tree root
    Flex root;          ///< Column: top bar over the body
    Flex body;          ///< Centred prompt over the hint
    Label prompt;       ///< What a confirmation does
    Label hint;         ///< Keys to press
    bool armed = false; ///< The next ENTER restarts
};

} // namespace ortxui

#endif /* ORTX_UI_LOADERVIEW_HPP */
