/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_STATIONDETAILVIEW_HPP
#define ORTX_UI_STATIONDETAILVIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "views/SettingsListView.hpp"
#include "core/stations.h"

namespace ortxui
{

/**
 * One APRS station heard: its symbol, position, distance and bearing from
 * us, course and speed, altitude, last comment or status, the frequency it
 * announced, and how long ago it was heard. ENTER on the last row writes
 * it a message.
 */
class StationDetailView : public SettingsListView
{
public:
    /** Constructor. */
    StationDetailView() = default;

    /** Destructor. */
    ~StationDetailView() = default;

    /**
     * Choose the station the next StationDetail screen shows.
     *
     * @param call: its callsign, or an object's name.
     */
    static void open(const char *call);

    /** Build the rows. */
    void build() override;

    /** Follow the station while the screen shows. */
    void syncFromState(const state_t &s) override;

private:
    RowKind rowKind(uint8_t row) const override;

    void formatValue(uint8_t row, char *out, size_t cap) override;

    NavIntent onActivate(uint8_t row) override;

    /** Refresh every row. */
    void refreshAll();

    enum Row : uint8_t {
        RowSymbol,   ///< Its symbol
        RowPosition, ///< Latitude and longitude
        RowRange,    ///< Distance and bearing from us
        RowCourse,   ///< Course and speed
        RowAltitude, ///< Altitude
        RowComment,  ///< Its last comment or status
        RowFreq,     ///< The frequency it announced
        RowHeard,    ///< How long ago
        RowMessage,  ///< Write it a message
        RowCount,    ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
    char comment[STATION_TEXT_LEN] = {};       ///< The comment shown
    uint32_t shownSecond = 0;                  ///< Second last refreshed
};

} // namespace ortxui

#endif /* ORTX_UI_STATIONDETAILVIEW_HPP */
