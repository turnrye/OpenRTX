/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/TetraView.hpp"
#include "views/DstPicker.hpp"
#include "base/UiFormat.hpp"
#include "views/UiMemory.hpp"
#include "core/state.h"

#include <cstdio>

namespace ortxui
{

static_assert(TETRA_SCAN_MAX == 4, "a row for each group of the scan list");

void TetraView::build()
{
    items[RowId].label = STR(radioId);
    items[RowTalkgroup].label = STR(talkgroup);
    items[RowCallType].label = STR(callType);
    items[RowDirect].label = STR(directMode);
    items[RowDirect].checkbox = true;
    items[RowDirect].checked = state.settings.tetra_direct;
    items[RowAllCalls].label = STR(allCalls);
    items[RowAllCalls].checkbox = true;
    items[RowAllCalls].checked = state.settings.tetra_rx_all;
    items[RowMcc].label = STR(countryCode);
    items[RowMnc].label = STR(networkCode);
    items[RowScan1].label = STR(scanGroup1);
    items[RowScan2].label = STR(scanGroup2);
    items[RowScan3].label = STR(scanGroup3);
    items[RowScan4].label = STR(scanGroup4);
    buildList(STR(tetra), items.data(), RowCount);
}

TetraView::RowKind TetraView::rowKind(uint8_t row) const
{
    switch (row) {
        case RowTalkgroup:
            return RowKind::Action;
        case RowDirect:
        case RowAllCalls:
            return RowKind::Checkbox;
        case RowCallType:
            return RowKind::Stepper;
        default:
            return RowKind::Custom;
    }
}

void TetraView::formatValue(uint8_t row, char *out, size_t cap)
{
    const struct settings &st = state.settings;
    if (row == RowTalkgroup) {
        sniprintf(out, cap, "%lu", static_cast<unsigned long>(st.tetra_dstId));
        return;
    }

    sniprintf(
        out, cap, "%s",
        (st.tetra_private_call ? STR(privateCall) : STR(groupCall)).str());
}

NavIntent TetraView::onActivate(uint8_t row)
{
    (void)row;
    if (DstPicker::open(OPMODE_TETRA))
        return NavIntent::push(ViewId::TextInput);

    return NavIntent::none();
}

void TetraView::onAdjust(uint8_t row, int8_t dir)
{
    (void)row;
    (void)dir;
    struct settings &st = state.settings;
    st.tetra_private_call = static_cast<uint8_t>(st.tetra_private_call ^ 1u);
    requestSyncRtx();
}

void TetraView::onToggle(uint8_t row, bool on)
{
    if (row == RowDirect)
        state.settings.tetra_direct = on;
    else
        state.settings.tetra_rx_all = on;

    requestSyncRtx();
}

void TetraView::idField(uint8_t row, IdField &f) const
{
    const struct settings &st = state.settings;
    f.min = 0;
    f.base = 10;
    f.digits = 0;

    switch (row) {
        case RowMcc:
            f.value = st.tetra_mcc;
            f.min = 1;
            f.max = TETRA_MCC_MAX;
            break;
        case RowMnc:
            f.value = st.tetra_mnc;
            f.max = TETRA_MNC_MAX;
            break;
        case RowId:
            f.value = st.tetra_issi;
            f.max = TETRA_SSI_MAX;
            break;
        default:
            // A group of the scan list, 0 when the entry is not used
            f.value = st.tetra_scan[row - RowScan1];
            f.max = TETRA_SSI_MAX;
            break;
    }
}

void TetraView::storeId(uint8_t row, uint32_t value)
{
    struct settings &st = state.settings;

    switch (row) {
        case RowMcc:
            st.tetra_mcc = static_cast<uint16_t>(value);
            break;
        case RowMnc:
            st.tetra_mnc = static_cast<uint16_t>(value);
            break;
        case RowId:
            st.tetra_issi = value;
            break;
        default:
            st.tetra_scan[row - RowScan1] = value;
            break;
    }

    requestSyncRtx();
}

} // namespace ortxui
