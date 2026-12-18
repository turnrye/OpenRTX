/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_APRSVIEW_HPP
#define ORTX_UI_APRSVIEW_HPP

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
 * The APRS station: the stations heard, the messages, a beacon now, and the
 * settings, with the last beacon's age and whether there is a position.
 */
class AprsView : public SettingsListView
{
public:
    /** Constructor. */
    AprsView() = default;

    /** Destructor. */
    ~AprsView() = default;

    /** Build the rows. */
    void build() override;

    /** Follow the station count, the messages and the beacon's age. */
    void syncFromState(const state_t &s) override;

private:
    RowKind rowKind(uint8_t row) const override;

    void formatValue(uint8_t row, char *out, size_t cap) override;

    NavIntent onActivate(uint8_t row) override;

    enum Row : uint8_t {
        RowStations, ///< The stations heard, and how many
        RowMessages, ///< The inbox, and how many unread
        RowBeacon,   ///< Beacon now, and the last one's age
        RowSettings, ///< The APRS settings
        RowCount,    ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
    uint32_t shownSecond = 0;                  ///< Second last refreshed
};

} // namespace ortxui

#endif /* ORTX_UI_APRSVIEW_HPP */
