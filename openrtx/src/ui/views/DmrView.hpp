/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_DMRVIEW_HPP
#define ORTX_UI_DMRVIEW_HPP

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
 * Settings > DMR: the radio's ID, the talkgroup it calls, the colour code
 * and timeslot it works on, group or private calls, whether it plays calls to
 * every talkgroup, and whether it sends the callsign as talker alias.
 */
class DmrView : public IdSettingsView
{
public:
    /** Constructor. */
    DmrView() = default;

    /** Destructor. */
    ~DmrView() = default;

    /** Build the rows from the live settings. */
    void build() override;

private:
    /**
     * The radio ID is Custom, the talkgroup an Action, All Calls and Talker
     * Alias Checkboxes, the rest Steppers.
     */
    RowKind rowKind(uint8_t row) const override;

    /** Render the talkgroup or a Stepper's value. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /** Open the destination picker on the talkgroup. */
    NavIntent onActivate(uint8_t row) override;

    /** Step a Stepper's value. */
    void onAdjust(uint8_t row, int8_t dir) override;

    /** Apply All Calls or Talker Alias. */
    void onToggle(uint8_t row, bool on) override;

    /** Describe the radio ID. */
    void idField(uint8_t row, IdField &f) const override;

    /** Store the radio ID. */
    void storeId(uint8_t row, uint32_t value) override;

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowId,        ///< Radio ID
        RowTalkgroup, ///< Destination talkgroup or ID
        RowColorCode, ///< Colour code
        RowTimeslot,  ///< Timeslot
        RowAccess,    ///< Direct or through a repeater
        RowCallType,  ///< Group or private call
        RowAllCalls,  ///< Play calls to every talkgroup
        RowAlias,     ///< Send the callsign as talker alias
        RowCount,     ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
};

} // namespace ortxui

#endif /* ORTX_UI_DMRVIEW_HPP */
