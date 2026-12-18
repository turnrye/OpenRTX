/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_HEARDVIEW_HPP
#define ORTX_UI_HEARDVIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>
#include "views/View.hpp"
#include "layout/Flex.hpp"
#include "widgets/Label.hpp"
#include "widgets/List.hpp"
#include "core/heard.h"

namespace ortxui
{

/**
 * Last Heard: the stations the radio heard, newest first, each with its
 * mode, whom it called last and how long ago. ENTER calls the station back:
 * a DMR private call, the M17 destination or the D-STAR UR set to it, or
 * the P25 talkgroup it spoke on; the tuner screen shows again. # keeps the
 * station in the contacts, on a radio whose codeplug can be written
 * (CONFIG_CPS_WRITE).
 */
class HeardView : public View, public ListModel
{
public:
    /** Constructor. */
    HeardView() = default;

    /** Destructor. */
    ~HeardView() = default;

    /** Build the widget tree. */
    void build() override;

    /** Follow the stations heard while the screen shows. */
    void syncFromState(const state_t &s) override;

    /**
     * Call the selected station back on ENTER, keep it in the contacts on
     * #, go back on ESC.
     */
    NavIntent onEvent(const Event &e) override;

    /** The view's widget-tree root. */
    Screen &screen() override
    {
        return tree;
    }

    /** The list, whose position UiMemory keeps. */
    List *list() override
    {
        return &listBox;
    }

    /** Get the number of stations heard. */
    uint16_t rowCount() const override;

    /** Fill a row: the station, and its mode, destination and age. */
    void rowAt(uint16_t index, ListItem &out) const override;

private:
    /** Show the list, or the empty state when nothing was heard. */
    void showEmpty();

    Screen tree;         ///< Widget-tree root
    Flex root;           ///< Column: top bar over the list
    List listBox;        ///< The stations
    Label emptyLabel;    ///< Shown instead of an empty list
    size_t shown = 0;    ///< Stations the list was built with
    uint32_t newest = 0; ///< Time of the newest station shown

    mutable char callBuf[HEARD_CALL_LEN] = {}; ///< Station of the last row
    mutable char valueBuf[32] = {};            ///< Value of the last row
};

} // namespace ortxui

#endif /* ORTX_UI_HEARDVIEW_HPP */
