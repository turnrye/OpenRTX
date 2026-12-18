/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_APRSSETTINGSVIEW_HPP
#define ORTX_UI_APRSSETTINGSVIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "views/SettingsListView.hpp"

namespace ortxui
{

/**
 * Settings > APRS: the station's SSID after the radio's callsign, how its
 * position is beaconed, its symbol, comment and path, the fixed position,
 * and a row that tunes the selected tuner to the APRS frequency.
 */
class AprsSettingsView : public SettingsListView
{
public:
    /** Constructor. */
    AprsSettingsView() = default;

    /** Destructor. */
    ~AprsSettingsView() = default;

    /** Build the rows, taking what a text editor wrote. */
    void build() override;

private:
    RowKind rowKind(uint8_t row) const override;

    void formatValue(uint8_t row, char *out, size_t cap) override;

    NavIntent onActivate(uint8_t row) override;

    void onAdjust(uint8_t row, int8_t dir) override;

    enum Row : uint8_t {
        RowSsid,     ///< SSID, 0-15
        RowBeacon,   ///< Off, manual, interval, smart
        RowInterval, ///< The interval, or SmartBeaconing's floor
        RowSymbol,   ///< Our symbol
        RowComment,  ///< Our comment
        RowPath,     ///< The digipeater path
        RowPosition, ///< GPS or fixed
        RowFixed,    ///< The fixed position, "lat,lon" in degrees
        RowTune,     ///< Tune the selected tuner to the APRS frequency
        RowCount,    ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
};

/**
 * Read a position typed as "lat,lon" in decimal degrees, south and west
 * negative.
 *
 * @param text: the text.
 * @param lat: set to the latitude, microdegrees.
 * @param lon: set to the longitude, microdegrees.
 * @return true if it is a position.
 */
bool parseAprsPosition(const char *text, int32_t *lat, int32_t *lon);

} // namespace ortxui

#endif /* ORTX_UI_APRSSETTINGSVIEW_HPP */
