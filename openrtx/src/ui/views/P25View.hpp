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
 * Settings > P25: the radio's ID, the talkgroup it calls, the NAC and the
 * destination check.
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
     * destination check a Checkbox.
     */
    RowKind rowKind(uint8_t row) const override;

    /** Render the talkgroup. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /** Open the destination picker on the talkgroup. */
    NavIntent onActivate(uint8_t row) override;

    /** Apply the destination check. */
    void onToggle(uint8_t row, bool on) override;

    /** Describe the radio ID or the NAC. */
    void idField(uint8_t row, IdField &f) const override;

    /** Store the radio ID or the NAC. */
    void storeId(uint8_t row, uint32_t value) override;

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowId,        ///< Radio ID
        RowTalkgroup, ///< Destination talkgroup
        RowNac,       ///< Network access code
        RowDstCheck,  ///< Play only calls to us
        RowCount,     ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
};

} // namespace ortxui

#endif /* ORTX_UI_P25VIEW_HPP */
