/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/P25View.hpp"
#include "views/DstPicker.hpp"
#include "views/TxTarget.hpp"
#include "core/beeps.h"
#include "core/voicePrompts.h"
#include "base/UiFormat.hpp"
#include "views/UiMemory.hpp"
#include "core/state.h"
#include "core/utils.h"

#include <algorithm>
#include <cstdio>

namespace ortxui
{

/** Largest NAC: twelve bits, three hex digits. */
static constexpr uint32_t NAC_MAX = 0xFFF;

/** Trunking modes, indexed by enum p25Trunk. */
static constexpr UiText TRUNK_LABELS[] = {
    STR(off),
    STR(trunkWatch),
    STR(trunkFollow),
};

void P25View::build()
{
    static_assert(ARRAY_SIZE(TRUNK_LABELS) == P25_TRUNK_MAX + 1,
                  "a trunking mode has no label");

    items[RowId].label = STR(radioId);
    items[RowTalkgroup].label = STR(talkgroup);
    items[RowNac].label = STR(NAC);
    items[RowAccess].label = STR(route);
    items[RowDstCheck].label = STR(tgRxCheck);
    items[RowDstCheck].checkbox = true;
    items[RowDstCheck].checked = state.settings.p25_dst_check;
    items[RowEmergency].label = STR(emergency);
    items[RowEmergency].checkbox = true;
    items[RowEmergency].checked = state.settings.p25_emergency;
    items[RowTrunking].label = STR(trunking);
#ifdef CONFIG_RTC
    items[RowNetTime].label = STR(networkTime);
    items[RowNetTime].checkbox = true;
    items[RowNetTime].checked = !state.settings.p25_net_time_off;
#endif
    items[RowModulation].label = STR(modulation);

    buildList(STR(p25), items.data(), RowCount);
}

P25View::RowKind P25View::rowKind(uint8_t row) const
{
    switch (row) {
        case RowDstCheck:
        case RowEmergency:
#ifdef CONFIG_RTC
        case RowNetTime:
#endif
            return RowKind::Checkbox;
        case RowTalkgroup:
            return RowKind::Action;
        case RowAccess:
        case RowTrunking:
        case RowModulation:
            return RowKind::Stepper;
        default:
            return RowKind::Custom;
    }
}

void P25View::formatValue(uint8_t row, char *out, size_t cap)
{
    const struct settings &st = state.settings;
    if (row == RowTalkgroup)
        sniprintf(out, cap, "%s%lu", STR(talkgroupShort).str(),
                  static_cast<unsigned long>(st.p25_dstId));
    else if (row == RowAccess)
        sniprintf(out, cap, "%s",
                  (txDirect() ? STR(direct) : STR(repeater)).str());
    else if (row == RowTrunking)
        sniprintf(out, cap, "%s", TRUNK_LABELS[st.p25_trunk].str());
    else
        sniprintf(
            out, cap, "%s",
            ((st.p25_mod == P25_MOD_CQPSK) ? STR(cqpsk) : STR(c4fm)).str());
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
    struct settings &st = state.settings;
    if (row == RowAccess) {
        if (!setTxDirect(!txDirect())) {
            vp_beep(BEEP_REFUSED, LONG_BEEP);
            return;
        }
    } else if (row == RowModulation) {
        // Two values: any step toggles it
        st.p25_mod = (st.p25_mod == P25_MOD_CQPSK) ? P25_MOD_C4FM :
                                                     P25_MOD_CQPSK;
    } else {
        const int32_t next = st.p25_trunk + dir;
        const int32_t mode = std::max<int32_t>(next, P25_TRUNK_OFF);
        st.p25_trunk =
            static_cast<uint8_t>(std::min<int32_t>(mode, P25_TRUNK_MAX));
    }
    requestSyncRtx();
}

void P25View::onToggle(uint8_t row, bool on)
{
    switch (row) {
        case RowEmergency:
            state.settings.p25_emergency = on;
            break;
#ifdef CONFIG_RTC
        case RowNetTime:
            /* The UI thread reads it for the next network time. */
            state.settings.p25_net_time_off = !on;
            return;
#endif
        default:
            state.settings.p25_dst_check = on;
            break;
    }
    requestSyncRtx();
}

void P25View::idField(uint8_t row, IdField &f) const
{
    const struct settings &st = state.settings;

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
    struct settings &st = state.settings;

    if (row == RowId)
        st.p25_srcId = value;
    else
        st.p25_nac = static_cast<uint16_t>(value);
    requestSyncRtx();
}

} // namespace ortxui
