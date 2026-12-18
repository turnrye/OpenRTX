/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/IdSettingsView.hpp"
#include "base/Event.hpp"
#include "base/UiFormat.hpp"
#include "core/beeps.h"
#include "core/state.h"
#include "core/voicePrompts.h"
#include "interfaces/delays.h"
#include "widgets/Charsets.hpp"

#include <cstdio>
#include <cstring>

namespace ortxui
{

void IdSettingsView::formatId(uint8_t row, char *out, size_t cap) const
{
    IdField f;
    idField(row, f);
    if (f.base == 16)
        sniprintf(out, cap, "%0*lX", static_cast<int>(f.digits),
                  static_cast<unsigned long>(f.value));
    else
        sniprintf(out, cap, "%lu", static_cast<unsigned long>(f.value));
}

void IdSettingsView::bindId(uint8_t row)
{
    IdField f;
    idField(row, f);
    const bool hex = (f.base == 16);
    const uint16_t cap = hex ? static_cast<uint16_t>(f.digits + 1) :
                               static_cast<uint16_t>(sizeof(idBuf));
    idInput.configure(idBuf, cap, hex ? CHARSET_HEX : CHARSET_DIGITS,
                      TextInput::Mode::SingleLine, FONT_SIZE_8PT);
    idInput.setMultiTap(hex ? MTAP_HEX : MTAP_DIGITS);
}

void IdSettingsView::onBeginEdit(uint8_t row)
{
    if (rowKind(row) != RowKind::Custom)
        return;
    formatId(row, idBuf, sizeof(idBuf));
    bindId(row);
    idInput.begin();
}

void IdSettingsView::refreshCustom(uint8_t row, bool speak)
{
    if (editing && (editRow == row)) {
        idInput.formatBracketed(values(row), VALUE_SIZE);
        if (speak && (state.settings.vpLevel >= vpLow))
            vp_announceInputChar(idInput.cursorChar());
    } else {
        formatId(row, values(row), VALUE_SIZE);
    }
    listBox.invalidate();
}

void IdSettingsView::saveCustom(EditBlob<CUSTOM_EDIT> &e) const
{
    IdEdit d;
    memcpy(d.text, idBuf, sizeof(d.text));
    d.cursor = static_cast<uint8_t>(idInput.cursor());
    e.put(d);
}

void IdSettingsView::restoreCustom(const EditBlob<CUSTOM_EDIT> &e)
{
    IdEdit d;
    e.get(d);
    memcpy(idBuf, d.text, sizeof(idBuf));
    bindId(editRow);
    idInput.resume(d.cursor, 0);
    refreshCustom(editRow, false);
}

bool IdSettingsView::onEditEvent(const Event &e)
{
    if (rowKind(editRow) != RowKind::Custom)
        return false;

    switch (idInput.handleEvent(e, getTick())) {
        case TextInput::KeyResult::Committed: {
            IdField f;
            idField(editRow, f);
            const uint32_t value = parseId(idBuf, f.base, UINT32_MAX);
            if ((value < f.min) || (value > f.max)) {
                /* Refuse a number out of range: keep editing it. */
                vp_beep(BEEP_REFUSED, LONG_BEEP);
                break;
            }

            storeId(editRow, value);
            endEdit();
            break;
        }

        case TextInput::KeyResult::Cancelled:
            endEdit();
            break;

        case TextInput::KeyResult::Editing:
            refreshCustom(editRow, true);
            break;

        default:
            break;
    }
    return true;
}

} // namespace ortxui
