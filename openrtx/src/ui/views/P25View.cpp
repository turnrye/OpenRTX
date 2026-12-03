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

void P25View::build()
{
    items[RowId].label = STR(radioId);
    items[RowTalkgroup].label = STR(talkgroup);
    items[RowNac].label = STR(NAC);
    items[RowDstCheck].label = STR(tgRxCheck);
    items[RowDstCheck].checkbox = true;
    items[RowDstCheck].checked = state.settings.p25_dst_check;

    buildList(STR(p25), items.data(), RowCount);
}

P25View::RowKind P25View::rowKind(uint8_t row) const
{
    return (row == RowDstCheck) ? RowKind::Checkbox : RowKind::Custom;
}

void P25View::onToggle(uint8_t row, bool on)
{
    /* The destination check is the only Checkbox row. */
    (void)row;
    state.settings.p25_dst_check = on;
    requestSyncRtx();
}

void P25View::idField(uint8_t row, IdField &f) const
{
    const settings_t &st = state.settings;

    if (row == RowNac) {
        f.value = st.p25_nac & NAC_MAX;
        f.min = 0;
        f.max = NAC_MAX;
        f.base = 16;
        f.digits = 3;
        return;
    }

    /* A unit ID of 0 is unset; a talkgroup is never 0. */
    const bool unit = (row == RowId);
    f.value = unit ? st.p25_srcId : st.p25_dstId;
    f.min = unit ? 0 : 1;
    f.max = unit ? P25_UNIT_ID_MAX : P25_TALKGROUP_MAX;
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
