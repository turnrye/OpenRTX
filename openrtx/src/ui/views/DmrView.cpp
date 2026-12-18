/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/DmrView.hpp"
#include "views/DstPicker.hpp"
#include "views/TxTarget.hpp"
#include "core/beeps.h"
#include "core/voicePrompts.h"
#include "base/UiFormat.hpp"
#include "views/UiMemory.hpp"
#include "core/state.h"

#include <cstdio>

namespace ortxui
{

/** Highest DMR colour code. */
static constexpr uint8_t COLOR_CODE_MAX = 15;

void DmrView::build()
{
    items[RowId].label = STR(radioId);
    items[RowTalkgroup].label = STR(talkgroup);
    items[RowColorCode].label = STR(colorCode);
    items[RowTimeslot].label = STR(timeslot);
    items[RowAccess].label = STR(route);
    items[RowCallType].label = STR(callType);
    items[RowAllCalls].label = STR(allCalls);
    items[RowAllCalls].checkbox = true;
    items[RowAllCalls].checked = state.settings.dmr_rx_promisc;
    items[RowAlias].label = STR(talkerAlias);
    items[RowAlias].checkbox = true;
    items[RowAlias].checked = (state.settings.dmr_alias_off == 0);

    /*
     * The talker alias rides in voice calls: without a DMR vocoder none goes
     * out, so its row, the last one, is left off the list.
     */
#ifdef CONFIG_DMR_NO_VOICE
    buildList(STR(dmr), items.data(), RowAlias);
#else
    buildList(STR(dmr), items.data(), RowCount);
#endif
}

DmrView::RowKind DmrView::rowKind(uint8_t row) const
{
    switch (row) {
        case RowId:
            return RowKind::Custom;
        case RowTalkgroup:
            return RowKind::Action;
        case RowAllCalls:
        case RowAlias:
            return RowKind::Checkbox;
        default:
            return RowKind::Stepper;
    }
}

void DmrView::formatValue(uint8_t row, char *out, size_t cap)
{
    const struct settings &st = state.settings;

    switch (row) {
        case RowTalkgroup:
            sniprintf(
                out, cap, "%s%lu",
                (st.dmr_private_call ? STR(idShort) : STR(talkgroupShort)).str(),
                static_cast<unsigned long>(st.dmr_talkgroup));
            break;
        case RowColorCode:
            sniprintf(out, cap, "%u", static_cast<unsigned>(st.dmr_colorcode));
            break;
        case RowTimeslot:
            sniprintf(out, cap, "%s%u", STR(timeslotShort).str(),
                      static_cast<unsigned>(st.dmr_timeslot + 1u));
            break;
        case RowAccess:
            sniprintf(out, cap, "%s",
                      (txDirect() ? STR(direct) : STR(repeater)).str());
            break;
        default: /* RowCallType */
            sniprintf(
                out, cap, "%s",
                (st.dmr_private_call ? STR(privateCall) : STR(groupCall)).str());
            break;
    }
}

void DmrView::onAdjust(uint8_t row, int8_t dir)
{
    struct settings &st = state.settings;

    switch (row) {
        case RowColorCode:
            st.dmr_colorcode = static_cast<uint8_t>(
                (st.dmr_colorcode + dir + COLOR_CODE_MAX + 1)
                % (COLOR_CODE_MAX + 1));
            break;
        case RowTimeslot:
            st.dmr_timeslot = static_cast<uint8_t>(st.dmr_timeslot ^ 1u);
            break;
        case RowAccess:
            if (!setTxDirect(!txDirect())) {
                vp_beep(BEEP_REFUSED, LONG_BEEP);
                return;
            }
            break;
        default: /* RowCallType */
            st.dmr_private_call = static_cast<uint8_t>(st.dmr_private_call
                                                       ^ 1u);
            break;
    }
    requestSyncRtx();
}

NavIntent DmrView::onActivate(uint8_t row)
{
    /* The talkgroup is the only Action row. */
    (void)row;
    if (DstPicker::open(OPMODE_DMR))
        return NavIntent::push(ViewId::TextInput);
    return NavIntent::none();
}

void DmrView::onToggle(uint8_t row, bool on)
{
    if (row == RowAlias)
        state.settings.dmr_alias_off = !on;
    else
        state.settings.dmr_rx_promisc = on;
    requestSyncRtx();
}

void DmrView::idField(uint8_t row, IdField &f) const
{
    /* The radio ID is the only Custom row. */
    (void)row;
    f.value = state.settings.dmr_id;
    f.min = 0;
    f.max = ID_MAX;
    f.base = 10;
    f.digits = 0;
}

void DmrView::storeId(uint8_t row, uint32_t value)
{
    /* The radio ID is the only Custom row. */
    (void)row;
    state.settings.dmr_id = value;
    requestSyncRtx();
}

} // namespace ortxui
