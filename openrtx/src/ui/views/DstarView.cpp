/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/DstarView.hpp"
#include "views/TextInputView.hpp"
#include "views/TxTarget.hpp"
#include "views/UiMemory.hpp"
#include "core/beeps.h"
#include "core/dstar_route.h"
#include "core/state.h"
#include "core/voicePrompts.h"
#include "widgets/Charsets.hpp"

#include <cstdio>
#include <cstring>

namespace ortxui
{

/** RPT1 as it was when its editor opened, to see whether it changed. */
static char rpt1Before[DSTAR_CALL_SIZE];

/** The RPT1 editor is open: a new repeater there brings its gateway. */
static bool rpt1Edited;

/**
 * Copy a callsign field.
 *
 * @param dst: destination, DSTAR_CALL_SIZE bytes.
 * @param src: source, terminated.
 */
static void copyCall(char *dst, const char *src)
{
    strncpy(dst, src, DSTAR_CALL_SIZE - 1);
    dst[DSTAR_CALL_SIZE - 1] = '\0';
}

void DstarView::build()
{
    struct settings &st = state.settings;

    /* A repeater typed in RPT1 is written the way it goes on air, and
     * brings its gateway into RPT2 as DR mode does. */
    if (!dstarRoute_isDirect(st.dstar_rpt1)) {
        dstarRoute_repeater(st.dstar_rpt1);
        if ((rpt1Edited && (strcmp(st.dstar_rpt1, rpt1Before) != 0))
            || dstarRoute_isDirect(st.dstar_rpt2))
            dstarRoute_gateway(st.dstar_rpt1, st.dstar_rpt2);
        copyCall(uiMemory.dstarRepeater, st.dstar_rpt1);
    }
    copyCall(rpt1Before, st.dstar_rpt1);
    rpt1Edited = false;

    items[RowMy].label = STR(dstarMy);
    items[RowUr].label = STR(dstarUr);
    items[RowRoute].label = STR(route);
    items[RowRpt1].label = STR(dstarRpt1);
    items[RowRpt2].label = STR(dstarRpt2);
    items[RowMessage].label = STR(message);
    /* The message is longer than a value buffer: the list ellipsizes it. */
    items[RowMessage].value = st.dstar_message;

    buildList(STR(dstar), items.data(), RowCount);
}

DstarView::RowKind DstarView::rowKind(uint8_t row) const
{
    return (row == RowRoute) ? RowKind::Stepper : RowKind::Action;
}

void DstarView::formatValue(uint8_t row, char *out, size_t cap)
{
    const struct settings &st = state.settings;

    switch (row) {
        case RowMy:
            if (st.dstar_suffix[0] != '\0')
                sniprintf(out, cap, "%s/%s", st.callsign, st.dstar_suffix);
            else
                sniprintf(out, cap, "%s", st.callsign);
            break;
        case RowUr:
            sniprintf(out, cap, "%s", st.dstar_ur);
            break;
        case RowRoute:
            sniprintf(out, cap, "%s",
                      (dstarRoute_isDirect(st.dstar_rpt1) ? STR(direct) :
                                                            STR(repeater))
                          .str());
            break;
        case RowRpt1:
            sniprintf(out, cap, "%s", st.dstar_rpt1);
            break;
        default: /* RowRpt2 */
            sniprintf(out, cap, "%s", st.dstar_rpt2);
            break;
    }
}

NavIntent DstarView::onActivate(uint8_t row)
{
    struct settings &st = state.settings;
    bool opened;

    switch (row) {
        case RowMy:
            opened = TextInputView::open(STR(suffix), st.dstar_suffix,
                                         sizeof(st.dstar_suffix),
                                         CHARSET_CALLSIGN, MTAP_CALLSIGN,
                                         /*multiline=*/false, /*rtx=*/true);
            break;
        case RowUr:
            opened = TextInputView::open(STR(dstarUr), st.dstar_ur,
                                         sizeof(st.dstar_ur), CHARSET_CALLSIGN,
                                         MTAP_CALLSIGN, /*multiline=*/false,
                                         /*rtx=*/true);
            break;
        case RowRpt1:
            rpt1Edited = true;
            opened = TextInputView::open(STR(dstarRpt1), st.dstar_rpt1,
                                         sizeof(st.dstar_rpt1),
                                         CHARSET_CALLSIGN, MTAP_CALLSIGN,
                                         /*multiline=*/false, /*rtx=*/true);
            break;
        case RowRpt2:
            opened = TextInputView::open(STR(dstarRpt2), st.dstar_rpt2,
                                         sizeof(st.dstar_rpt2),
                                         CHARSET_CALLSIGN, MTAP_CALLSIGN,
                                         /*multiline=*/false, /*rtx=*/true);
            break;
        default: /* RowMessage */
            opened = TextInputView::open(STR(message), st.dstar_message,
                                         sizeof(st.dstar_message), CHARSET_TEXT,
                                         MTAP_TEXT, /*multiline=*/false,
                                         /*rtx=*/true);
            break;
    }

    return opened ? NavIntent::push(ViewId::TextInput) : NavIntent::none();
}

void DstarView::onAdjust(uint8_t row, int8_t dir)
{
    struct settings &st = state.settings;

    /* The route is the only Stepper; two values, any step toggles it. */
    (void)row;
    (void)dir;
    if (!dstarRoute_isDirect(st.dstar_rpt1)) {
        copyCall(uiMemory.dstarRepeater, st.dstar_rpt1);
        copyCall(st.dstar_rpt1, DSTAR_DIRECT);
        copyCall(st.dstar_rpt2, DSTAR_DIRECT);
        setTxDirect(true);
    } else if (!dstarRoute_isDirect(uiMemory.dstarRepeater)) {
        copyCall(st.dstar_rpt1, uiMemory.dstarRepeater);
        dstarRoute_gateway(st.dstar_rpt1, st.dstar_rpt2);
        setTxDirect(false);
    } else {
        /* No repeater known yet: type one in RPT1. */
        vp_beep(BEEP_REFUSED, LONG_BEEP);
        return;
    }

    copyCall(rpt1Before, st.dstar_rpt1);
    refreshValue(RowRpt1, false);
    refreshValue(RowRpt2, false);
    requestSyncRtx();
}

} // namespace ortxui
