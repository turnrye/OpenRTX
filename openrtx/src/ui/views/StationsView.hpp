/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_STATIONSVIEW_HPP
#define ORTX_UI_STATIONSVIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>
#include "views/View.hpp"
#include "layout/Flex.hpp"
#include "widgets/Label.hpp"
#include "widgets/List.hpp"
#include "core/stations.h"

namespace ortxui
{

/**
 * Write a station's distance and bearing from us, "12.3km 245", or nothing
 * without both positions.
 *
 * @param s: the station.
 * @param out: output buffer.
 * @param size: its size.
 * @return true if written.
 */
bool formatStationRange(const struct station &s, char *out, size_t size);

/**
 * Write how long ago a station was heard: seconds, minutes or hours.
 *
 * @param s: the station.
 * @param out: output buffer.
 * @param size: its size.
 */
void formatStationAge(const struct station &s, char *out, size_t size);

/**
 * The APRS stations heard, newest first: callsign, symbol, distance and
 * bearing from us, and how long ago. ENTER shows one.
 */
class StationsView : public View, public ListModel
{
public:
    /** Constructor. */
    StationsView() = default;

    /** Destructor. */
    ~StationsView() = default;

    /** Build the widget tree. */
    void build() override;

    /** Follow the stations heard while the screen shows. */
    void syncFromState(const state_t &s) override;

    /**
     * Show the station selected on ENTER.
     *
     * @param e: event.
     * @return the navigation.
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

    /** Fill a row: the station and its symbol, range and age. */
    void rowAt(uint16_t index, ListItem &out) const override;

private:
    /** Show the list, or the empty state when nothing was heard. */
    void showEmpty();

    Screen tree;         ///< Widget-tree root
    Flex root;           ///< Column: top bar over the list
    List listBox;        ///< The stations
    Label emptyLabel;    ///< Shown instead of an empty list
    size_t shown = 0;    ///< Stations the list was built with
    uint32_t newest = 0; ///< When the newest one shown was heard
    uint32_t second = 0; ///< Second the ages were last drawn

    mutable char callBuf[STATION_CALL_LEN + 4] = {}; ///< Label of a row
    mutable char valueBuf[32] = {};                  ///< Value of a row
};

} // namespace ortxui

#endif /* ORTX_UI_STATIONSVIEW_HPP */
