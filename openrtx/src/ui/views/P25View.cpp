/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/P25View.hpp"
#include "base/UiFormat.hpp"
#include "views/UiMemory.hpp"
#include "core/state.h"

#include <cstdio>

namespace ortxui
{

/** Largest NAC: twelve bits, three hex digits. */
static constexpr uint32_t NAC_MAX = 0xFFF;

/** Lowest TX baseband level. */
static constexpr int32_t TX_LEVEL_MIN = 1;

/** Highest TX baseband level. */
static constexpr int32_t TX_LEVEL_MAX = 255;

/** Name of each TX preamble, in p25_preamble_t order. */
static constexpr const char *PREAMBLES[P25_PREAMBLE_NUM] = {
    "EFJ 120ms", "EFJ 213ms", "KDW 120ms",
    "KDW 213ms", "TIA 120ms", "TIA 213ms",
};

void P25View::build()
{
    const settings_t &st = state.settings;

    items[RowId].label = STR(radioId);
    items[RowTalkgroup].label = STR(talkgroup);
    items[RowNac].label = STR(NAC);
    items[RowPreamble].label = STR(preamble);
    items[RowTxLevel].label = STR(txLevel);
    items[RowRxInvert].label = STR(rxInvert);
    items[RowRxInvert].checkbox = true;
    items[RowRxInvert].checked = st.p25_rx_invert;
    items[RowTxInvert].label = STR(txInvert);
    items[RowTxInvert].checkbox = true;
    items[RowTxInvert].checked = st.p25_tx_invert;
    items[RowDstCheck].label = STR(tgRxCheck);
    items[RowDstCheck].checkbox = true;
    items[RowDstCheck].checked = st.p25_dst_check;

    buildList(STR(p25), items.data(), RowCount);
}

P25View::RowKind P25View::rowKind(uint8_t row) const
{
    switch (row) {
        case RowId:
        case RowTalkgroup:
        case RowNac:
            return RowKind::Custom;
        case RowPreamble:
        case RowTxLevel:
            return RowKind::Stepper;
        default:
            return RowKind::Checkbox;
    }
}

void P25View::formatValue(uint8_t row, char *out, size_t cap)
{
    const settings_t &st = state.settings;

    if (row == RowPreamble) {
        const uint8_t p = (st.p25_preamble < P25_PREAMBLE_NUM) ?
                              st.p25_preamble :
                              static_cast<uint8_t>(P25_PREAMBLE_KENWOOD_SHORT);
        sniprintf(out, cap, "%s", PREAMBLES[p]);
    } else { /* RowTxLevel */
        sniprintf(out, cap, "%u", static_cast<unsigned>(st.p25_tx_level));
    }
}

void P25View::onAdjust(uint8_t row, int8_t dir)
{
    settings_t &st = state.settings;

    if (row == RowPreamble) {
        st.p25_preamble = static_cast<uint8_t>(
            (st.p25_preamble + dir + P25_PREAMBLE_NUM) % P25_PREAMBLE_NUM);
    } else { /* RowTxLevel, wrapping at either end */
        int32_t level = st.p25_tx_level + dir;
        if (level > TX_LEVEL_MAX)
            level = TX_LEVEL_MIN;
        else if (level < TX_LEVEL_MIN)
            level = TX_LEVEL_MAX;
        st.p25_tx_level = static_cast<uint8_t>(level);
    }
    requestSyncRtx();
}

void P25View::onToggle(uint8_t row, bool on)
{
    settings_t &st = state.settings;

    switch (row) {
        case RowRxInvert:
            st.p25_rx_invert = on;
            break;
        case RowTxInvert:
            st.p25_tx_invert = on;
            break;
        default: /* RowDstCheck */
            st.p25_dst_check = on;
            break;
    }
    requestSyncRtx();
}

void P25View::idField(uint8_t row, IdField &f) const
{
    const settings_t &st = state.settings;

    if (row == RowNac) {
        f.value = st.p25_nac & NAC_MAX;
        f.max = NAC_MAX;
        f.base = 16;
        f.digits = 3;
        return;
    }

    f.value = (row == RowId) ? st.p25_srcId : st.p25_dstId;
    f.max = ID_MAX;
    f.base = 10;
    f.digits = 0;
}

void P25View::storeId(uint8_t row, uint32_t value)
{
    settings_t &st = state.settings;

    switch (row) {
        case RowId:
            st.p25_srcId = value;
            break;
        case RowTalkgroup:
            st.p25_dstId = value;
            break;
        default: /* RowNac */
            st.p25_nac = static_cast<uint16_t>(value);
            break;
    }
    requestSyncRtx();
}

} // namespace ortxui
