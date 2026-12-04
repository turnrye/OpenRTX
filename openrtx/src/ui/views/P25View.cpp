/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/P25View.hpp"
#include "views/DstPicker.hpp"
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
    items[RowCallType].label = STR(callType);
    items[RowEmergency].label = STR(emergency);
    items[RowEmergency].checkbox = true;
    items[RowEmergency].checked = state.settings.p25_emergency;
    items[RowModulation].label = STR(modulation);

    buildList(STR(p25), items.data(), RowCount);
}

P25View::RowKind P25View::rowKind(uint8_t row) const
{
    switch (row) {
        case RowTalkgroup:
            return RowKind::Action;
        case RowDstCheck:
        case RowEmergency:
            return RowKind::Checkbox;
        case RowCallType:
        case RowModulation:
            return RowKind::Stepper;
        default:
            return RowKind::Custom;
    }
}

void P25View::formatValue(uint8_t row, char *out, size_t cap)
{
    const settings_t &st = state.settings;
    if (row == RowTalkgroup)
        sniprintf(out, cap, "%lu", static_cast<unsigned long>(st.p25_dstId));
    else if (row == RowModulation)
        sniprintf(
            out, cap, "%s",
            ((st.p25_mod == P25_MOD_CQPSK) ? STR(cqpsk) : STR(c4fm)).str());
    else
        sniprintf(
            out, cap, "%s",
            (st.p25_private_call ? STR(privateCall) : STR(groupCall)).str());
}

NavIntent P25View::onActivate(uint8_t row)
{
    /* The talkgroup is the only Action row. */
    (void)row;
    if (DstPicker::open(OPMODE_P25))
        return NavIntent::push(ViewId::TextInput);
    return NavIntent::none();
}

void P25View::onAdjust(uint8_t row, int8_t dir)
{
    /* Both Stepper rows have two values: any step toggles them. */
    (void)dir;
    settings_t &st = state.settings;
    if (row == RowModulation) {
        st.p25_mod = (st.p25_mod == P25_MOD_CQPSK) ? P25_MOD_C4FM :
                                                     P25_MOD_CQPSK;
    } else {
        st.p25_private_call = static_cast<uint8_t>(st.p25_private_call ^ 1u);
    }
    requestSyncRtx();
}

void P25View::onToggle(uint8_t row, bool on)
{
    if (row == RowEmergency)
        state.settings.p25_emergency = on;
    else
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

    /* A unit ID of 0 is unset. */
    f.value = st.p25_srcId;
    f.min = 0;
    f.max = P25_UNIT_ID_MAX;
    f.base = 10;
    f.digits = 0;
}

void P25View::storeId(uint8_t row, uint32_t value)
{
    settings_t &st = state.settings;

    if (row == RowId)
        st.p25_srcId = value;
    else
        st.p25_nac = static_cast<uint16_t>(value);
    requestSyncRtx();
}

} // namespace ortxui
