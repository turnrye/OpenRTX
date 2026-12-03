/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/M17View.hpp"
#include "views/TextInputView.hpp"
#include "core/state.h"
#include "core/voicePrompts.h"
#include "core/voicePromptUtils.h"
#include "widgets/Charsets.hpp"

#include <cstdio>

namespace ortxui
{

void M17View::build()
{
    /* Meta text is longer than a value buffer: show the live settings text,
     * ellipsized by the list. */
    items[RowMeta].label = STR(metaText);
    items[RowMeta].value = state.settings.M17_meta_text;
    items[RowCan].label = STR(CAN);
    items[RowCanRx].label = STR(canRxCheck);
    items[RowCanRx].checkbox = true;
    items[RowCanRx].checked = state.settings.m17_can_rx;

    buildList(STR(m17), items.data(), RowCount);
}

M17View::RowKind M17View::rowKind(uint8_t row) const
{
    switch (row) {
        case RowMeta:
            return RowKind::Action;
        case RowCanRx:
            return RowKind::Checkbox;
        default: /* RowCan */
            return RowKind::Stepper;
    }
}

void M17View::formatValue(uint8_t row, char *out, size_t cap)
{
    /* CAN is the only Stepper row. */
    (void)row;
    sniprintf(out, cap, "%u", static_cast<unsigned>(state.settings.m17_can));
}

void M17View::onAdjust(uint8_t row, int8_t dir)
{
    /* CAN is the only Stepper row. */
    (void)row;
    settings_t &st = state.settings;
    st.m17_can = static_cast<uint8_t>((st.m17_can + dir + 16) % 16);
    requestSyncRtx();
}

void M17View::onToggle(uint8_t row, bool on)
{
    /* CAN RX is the only Checkbox row. */
    (void)row;
    state.settings.m17_can_rx = on;
    requestSyncRtx();
}

void M17View::announceValue(uint8_t row, const UiText &value,
                            vpQueueFlags flags)
{
    if (row == RowCan)
        vp_announceSettingsInt(&currentLanguage->CAN, flags,
                               state.settings.m17_can);
    else
        SettingsListView::announceValue(row, value, flags);
}

NavIntent M17View::onActivate(uint8_t row)
{
    /* Meta Txt is long free text: hand it to the shared modal editor. */
    if ((row == RowMeta)
        && TextInputView::open(STR(metaText), state.settings.M17_meta_text,
                               sizeof(state.settings.M17_meta_text),
                               CHARSET_TEXT, MTAP_TEXT, /*multiline=*/true,
                               /*rtx=*/false))
        return NavIntent::push(ViewId::TextInput);
    return NavIntent::none();
}

} // namespace ortxui
