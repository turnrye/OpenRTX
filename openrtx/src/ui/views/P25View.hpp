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
#include "hwconfig.h"

namespace ortxui
{

/**
 * Settings > P25: the radio's ID, the talkgroup or unit it calls, the NAC,
 * the destination check, group or unit-to-unit calls, the emergency state,
 * the trunking mode and, with CONFIG_RTC, whether the clock is set from the
 * trunking network time.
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
     * destination check, the emergency state and the network time
     * Checkboxes, the call type and the trunking mode Steppers.
     */
    RowKind rowKind(uint8_t row) const override;

    /** Render the talkgroup, the call type and the trunking mode. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /** Open the destination picker on the talkgroup. */
    NavIntent onActivate(uint8_t row) override;

    /**
     * Switch between group and unit-to-unit calls, or step the trunking
     * mode.
     */
    void onAdjust(uint8_t row, int8_t dir) override;

    /** Apply the destination check, the emergency state or the network time. */
    void onToggle(uint8_t row, bool on) override;

    /** Describe the radio ID or the NAC. */
    void idField(uint8_t row, IdField &f) const override;

    /** Store the radio ID or the NAC. */
    void storeId(uint8_t row, uint32_t value) override;

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowId,        ///< Radio ID
        RowTalkgroup, ///< Destination talkgroup or unit ID
        RowNac,       ///< Network access code
        RowDstCheck,  ///< Play only calls to us
        RowCallType,  ///< Group or unit-to-unit call
        RowEmergency, ///< Emergency state
        RowTrunking,  ///< Trunking mode, enum p25Trunk
#ifdef CONFIG_RTC
        RowNetTime,   ///< Set the clock from the trunking network time
#endif
        RowCount,     ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
};

} // namespace ortxui

#endif /* ORTX_UI_P25VIEW_HPP */
