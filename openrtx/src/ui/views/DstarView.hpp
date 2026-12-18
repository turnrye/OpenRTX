/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_DSTARVIEW_HPP
#define ORTX_UI_DSTARVIEW_HPP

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
 * Settings > D-STAR: the four callsigns of a D-STAR header and the slow
 * data message. MY is the radio's callsign and its suffix; UR the station
 * or command called, CQCQCQ for everyone; RPT1 and RPT2 the repeater and
 * its gateway, or DIRECT. The route switches between direct and repeater
 * the way radios with a DR mode do: a repeater typed in RPT1 gets its
 * gateway in RPT2, and direct mode keeps the repeater for coming back.
 */
class DstarView : public SettingsListView
{
public:
    /** Constructor. */
    DstarView() = default;

    /** Destructor. */
    ~DstarView() = default;

    /** Build the rows from the live settings, completing the route. */
    void build() override;

private:
    /** The route is a Stepper, the rest open the text editor. */
    RowKind rowKind(uint8_t row) const override;

    /** Render a row's value. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /**
     * Open the destination picker on UR, RPT1 or RPT2, the text editor on
     * the suffix or the message.
     */
    NavIntent onActivate(uint8_t row) override;

    /** Switch between direct and repeater. */
    void onAdjust(uint8_t row, int8_t dir) override;

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowMy,      ///< MY: the callsign and its suffix
        RowUr,      ///< UR: the station or command called
        RowRoute,   ///< Direct or through a repeater
        RowRpt1,    ///< RPT1: the repeater
        RowRpt2,    ///< RPT2: its gateway
        RowMessage, ///< Slow data text message
        RowCount,   ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
};

} // namespace ortxui

#endif /* ORTX_UI_DSTARVIEW_HPP */
