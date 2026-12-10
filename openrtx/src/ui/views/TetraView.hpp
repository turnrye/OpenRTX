/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_TETRAVIEW_HPP
#define ORTX_UI_TETRAVIEW_HPP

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
 * Settings > TETRA: the radio's identity, the group or unit it calls,
 * group or individual calls, direct or trunked mode, whether every call is
 * played, and the country and network codes of its network.
 */
class TetraView : public IdSettingsView
{
public:
    /** Constructor. */
    TetraView() = default;

    /** Destructor. */
    ~TetraView() = default;

    /** Build the rows from the live settings. */
    void build() override;

private:
    /**
     * The identity and the network codes are Custom, the talkgroup an
     * Action, direct mode and all calls Checkboxes, the call type a Stepper.
     */
    RowKind rowKind(uint8_t row) const override;

    /** Render the talkgroup and the call type. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /** Open the destination picker on the talkgroup. */
    NavIntent onActivate(uint8_t row) override;

    /** Switch between group and individual calls. */
    void onAdjust(uint8_t row, int8_t dir) override;

    /** Apply direct mode or all calls. */
    void onToggle(uint8_t row, bool on) override;

    /** Describe the identity or a network code. */
    void idField(uint8_t row, IdField &f) const override;

    /** Store the identity or a network code. */
    void storeId(uint8_t row, uint32_t value) override;

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowId,        ///< Individual identity
        RowTalkgroup, ///< Group or unit called
        RowCallType,  ///< Group or individual call
        RowDirect,    ///< Direct mode, not trunked
        RowAllCalls,  ///< Play every call
        RowMcc,       ///< Mobile country code
        RowMnc,       ///< Mobile network code
        RowCount,     ///< Number of rows
    };

    std::array<ListItem, RowCount> items = {}; ///< Rows
};

} // namespace ortxui

#endif /* ORTX_UI_TETRAVIEW_HPP */
