/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_M17VIEW_HPP
#define ORTX_UI_M17VIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstdint>
#include <cstddef>
#include "views/SettingsListView.hpp"

namespace ortxui
{

/**
 * The Settings > M17 screen:
 *  - Meta Txt: ENTER opens the text editor.
 *  - CAN: 0-15, stepped in place.
 *  - CAN RX Check: a checkbox, toggled by ENTER.
 *
 * The source callsign is the radio's, set in Settings > Radio. CAN and CAN RX
 * are copied to the radio on an rtx sync, so a change requests one.
 */
class M17View : public SettingsListView
{
public:
    /** Constructor. */
    M17View() = default;

    /** Destructor. */
    ~M17View() = default;

    /** Build the rows from the live settings. */
    void build() override;

private:
    /** Meta is an Action, CAN a Stepper, CAN RX a Checkbox. */
    RowKind rowKind(uint8_t row) const override;

    /** Render the CAN. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /** Step the CAN. */
    void onAdjust(uint8_t row, int8_t dir) override;

    /** Apply the CAN RX check. */
    void onToggle(uint8_t row, bool on) override;

    /** Speak the CAN as a number, the other rows as the base does. */
    void announceValue(uint8_t row, const UiText &value,
                       vpQueueFlags flags) override;

    /** Open the meta text editor. */
    NavIntent onActivate(uint8_t row) override;

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowMeta,  ///< Meta text sent with a transmission
        RowCan,   ///< Channel access number
        RowCanRx, ///< Receive only the CAN
        RowCount, ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
};

} // namespace ortxui

#endif /* ORTX_UI_M17VIEW_HPP */
