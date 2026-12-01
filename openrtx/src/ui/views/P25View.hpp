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
 * Settings > P25: the radio's ID, the talkgroup it calls, the NAC, the TX
 * preamble and level, the baseband inversions and the destination check.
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
    /** IDs and the NAC are Custom, the flags Checkboxes, the rest Steppers. */
    RowKind rowKind(uint8_t row) const override;

    /** Render the preamble or the TX level. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /** Step the preamble or the TX level. */
    void onAdjust(uint8_t row, int8_t dir) override;

    /** Apply an inversion or the destination check. */
    void onToggle(uint8_t row, bool on) override;

    /** Describe the radio ID, the talkgroup or the NAC. */
    void idField(uint8_t row, IdField &f) const override;

    /** Store the radio ID, the talkgroup or the NAC. */
    void storeId(uint8_t row, uint32_t value) override;

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowId,        ///< Radio ID
        RowTalkgroup, ///< Destination talkgroup
        RowNac,       ///< Network access code
        RowPreamble,  ///< TX preamble
        RowTxLevel,   ///< TX baseband level
        RowRxInvert,  ///< Invert the RX baseband
        RowTxInvert,  ///< Invert the TX baseband
        RowDstCheck,  ///< Play only calls to us
        RowCount,     ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
};

} // namespace ortxui

#endif /* ORTX_UI_P25VIEW_HPP */
