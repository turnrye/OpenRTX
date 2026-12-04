/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_P25VIEW_HPP
#define ORTX_UI_P25VIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "views/IdSettingsView.hpp"

namespace ortxui
{

/**
 * Settings > P25: the radio's ID, the talkgroup or unit it calls, the NAC,
 * the destination check, group or unit-to-unit calls and the emergency
 * state.
 */
class P25View : public IdSettingsView
{
public:
    /** Constructor. */
    P25View() = default;

    /** Destructor. */
    ~P25View() = default;

    /** Build the rows from the live settings. */
    void build() override;

private:
    /**
     * The radio ID and the NAC are Custom, the talkgroup an Action, the
     * destination check and the emergency state Checkboxes, the call type
     * and the receive modulation Steppers.
     */
    RowKind rowKind(uint8_t row) const override;

    /** Render the talkgroup, the call type and the modulation. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /** Open the destination picker on the talkgroup. */
    NavIntent onActivate(uint8_t row) override;

    /** Switch the call type or the receive modulation. */
    void onAdjust(uint8_t row, int8_t dir) override;

    /** Apply the destination check or the emergency state. */
    void onToggle(uint8_t row, bool on) override;

    /** Describe the radio ID or the NAC. */
    void idField(uint8_t row, IdField &f) const override;

    /** Store the radio ID or the NAC. */
    void storeId(uint8_t row, uint32_t value) override;

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowId,         ///< Radio ID
        RowTalkgroup,  ///< Destination talkgroup or unit ID
        RowNac,        ///< Network access code
        RowDstCheck,   ///< Play only calls to us
        RowCallType,   ///< Group or unit-to-unit call
        RowEmergency,  ///< Emergency state
        RowModulation, ///< Receive modulation, C4FM or CQPSK
        RowCount,      ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
};

} // namespace ortxui

#endif /* ORTX_UI_P25VIEW_HPP */
