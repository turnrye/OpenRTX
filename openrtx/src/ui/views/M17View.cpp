/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/M17View.hpp"
#include "views/TextInputView.hpp"
#include "base/Event.hpp"
#include "views/UiMemory.hpp"
#include "interfaces/delays.h"
#include "core/state.h"
#include "core/voicePrompts.h"
#include "core/voicePromptUtils.h"
#include "rtx/rtx.h"
#include "widgets/Charsets.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>

namespace ortxui
{

#ifdef CONFIG_M17_REFLECTOR
/** Modules of a reflector, A to Z. */
static constexpr int MODULE_COUNT = 26;

/** Length of the mark ending a reflector cut short. */
static constexpr size_t ELLIPSIS_LEN = 3;
#endif

void M17View::build()
{
    items[RowCallsign].label = STR(callsign);
    /* Meta text is longer than a value buffer: show the live settings text,
     * ellipsized by the list. */
    items[RowMeta].label = STR(metaText);
    items[RowMeta].value = state.channel.M17_meta_text;
    items[RowCan].label = STR(CAN);
    items[RowCanRx].label = STR(canRxCheck);
    items[RowCanRx].checkbox = true;
    items[RowCanRx].checked = state.settings.m17_can_rx;
#ifdef CONFIG_M17_REFLECTOR
    items[RowReflector].label = STR(reflector);
    items[RowModule].label = STR(module);
    items[RowLink].checkbox = true;
    items[RowLink].checked = state.settings.m17_refl_enabled;
    showLink(rtx_getStatus()->reflLink);
#endif

    buildList(STR(m17), items.data(), RowCount);
}

M17View::RowKind M17View::rowKind(uint8_t row) const
{
    switch (row) {
        case RowCallsign:
#ifdef CONFIG_M17_REFLECTOR
        case RowReflector:
#endif
            return RowKind::Custom;
        case RowMeta:
            return RowKind::Action;
        case RowCanRx:
#ifdef CONFIG_M17_REFLECTOR
        case RowLink:
#endif
            return RowKind::Checkbox;
        default: /* RowCan, RowModule */
            return RowKind::Stepper;
    }
}

void M17View::formatValue(uint8_t row, char *out, size_t cap)
{
#ifdef CONFIG_M17_REFLECTOR
    if (row == RowModule) {
        sniprintf(out, cap, "%c", state.settings.m17_refl_module);
        return;
    }
#endif

    /* CAN is the other Stepper row. */
    (void)row;
    sniprintf(out, cap, "%u", static_cast<unsigned>(state.channel.m17_can));
}

TextEntry M17View::textEntry() const
{
    if (!editing)
        return TextEntry::None;

#ifdef CONFIG_M17_REFLECTOR
    if ((editRow == RowReflector) || (editRow == RowModule))
        return TextEntry::Text;
#endif

    return (editRow == RowCallsign) ? TextEntry::Text : TextEntry::None;
}

void M17View::refreshCustom(uint8_t row, bool speak)
{
    (void)speak;

#ifdef CONFIG_M17_REFLECTOR
    if (row == RowReflector) {
        refreshHost();
        return;
    }
#endif

    (void)row;
    if (editing && (editRow == RowCallsign))
        callsign.formatBracketed(values(RowCallsign), VALUE_SIZE);
    else
        sniprintf(values(RowCallsign), VALUE_SIZE, "%s",
                  state.settings.callsign);
    listBox.invalidate();
}

void M17View::onBeginEdit(uint8_t row)
{
#ifdef CONFIG_M17_REFLECTOR
    /* The reflector is edited in the buffer of the modal editor, which is
     * free while this screen shows. */
    if ((row == RowReflector)
        && uiMemory.openEdit(STR(reflector), state.settings.m17_refl_host,
                             sizeof(state.settings.m17_refl_host), CHARSET_HOST,
                             MTAP_TEXT, /*multiline=*/false,
                             /*rtx=*/true)) {
        bindHost();
        host.begin();
    }
#endif

    if (row != RowCallsign)
        return;
    strncpy(callBuf, state.settings.callsign, sizeof(callBuf) - 1);
    callBuf[sizeof(callBuf) - 1] = '\0';
    bindCallsign();
    callsign.begin();
}

void M17View::bindCallsign()
{
    callsign.configure(callBuf, sizeof(callBuf), CHARSET_CALLSIGN,
                       TextInput::Mode::SingleLine, FONT_SIZE_8PT);
    callsign.setMultiTap(MTAP_CALLSIGN);
}

void M17View::saveCustom(EditBlob<CUSTOM_EDIT> &e) const
{
#ifdef CONFIG_M17_REFLECTOR
    if (editRow == RowReflector) {
        HostEdit h;
        h.cursor = host.cursor();
        e.put(h);
        return;
    }
#endif

    CallsignEdit c;
    memcpy(c.text, callBuf, sizeof(c.text));
    c.cursor = callsign.cursor();
    e.put(c);
}

void M17View::restoreCustom(const EditBlob<CUSTOM_EDIT> &e)
{
#ifdef CONFIG_M17_REFLECTOR
    if (editRow == RowReflector) {
        HostEdit h;
        e.get(h);
        bindHost();
        host.resume(h.cursor, 0);
        refreshHost();
        return;
    }
#endif

    CallsignEdit c;
    e.get(c);
    memcpy(callBuf, c.text, sizeof(callBuf));
    bindCallsign();
    callsign.resume(c.cursor, 0);
    refreshCustom(RowCallsign, false);
}

void M17View::onAdjust(uint8_t row, int8_t dir)
{
#ifdef CONFIG_M17_REFLECTOR
    if (row == RowModule) {
        struct settings &st = state.settings;
        const int module = (st.m17_refl_module - 'A' + dir + MODULE_COUNT)
                         % MODULE_COUNT;
        st.m17_refl_module = static_cast<char>('A' + module);
        requestSyncRtx();
        return;
    }
#endif

    /* CAN is the other Stepper row. */
    (void)row;
    state.channel.m17_can =
        static_cast<uint8_t>((state.channel.m17_can + dir + 16) % 16);
    requestSyncRtx();
}

void M17View::onToggle(uint8_t row, bool on)
{
#ifdef CONFIG_M17_REFLECTOR
    if (row == RowLink) {
        state.settings.m17_refl_enabled = on;
        requestSyncRtx();
        return;
    }
#endif

    /* CAN RX is the other Checkbox row. */
    (void)row;
    state.settings.m17_can_rx = on;
    requestSyncRtx();
}

void M17View::announceValue(uint8_t row, const UiText &value,
                            vpQueueFlags flags)
{
    if (row == RowCan)
        vp_announceSettingsInt(&currentLanguage->CAN, flags,
                               state.channel.m17_can);
    else
        SettingsListView::announceValue(row, value, flags);
}

NavIntent M17View::onActivate(uint8_t row)
{
    /* Meta Txt is long free text: hand it to the shared modal editor. */
    if ((row == RowMeta)
        && TextInputView::open(STR(metaText), state.channel.M17_meta_text,
                               sizeof(state.channel.M17_meta_text),
                               CHARSET_TEXT, MTAP_TEXT, /*multiline=*/true,
                               /*rtx=*/false))
        return NavIntent::push(ViewId::TextInput);
    return NavIntent::none();
}

#ifdef CONFIG_M17_REFLECTOR
const char *M17View::linkLabel(uint8_t link)
{
    switch (link) {
        case REFL_LINK_CONNECTING:
            return STR(linkConnecting).str();
        case REFL_LINK_UP:
            return STR(linkUp).str();
        case REFL_LINK_REFUSED:
            return STR(linkRefused).str();
        case REFL_LINK_OFF:
        default:
            return STR(off).str();
    }
}

void M17View::syncFromState(const state_t &s)
{
    View::syncFromState(s);

    const uint8_t link = rtx_getStatus()->reflLink;
    if (link == shownLink)
        return;

    showLink(link);
    listBox.invalidate();
}

void M17View::showLink(uint8_t link)
{
    shownLink = link;
    if (link == REFL_LINK_OFF)
        sniprintf(linkText, sizeof(linkText), "%s", STR(link).str());
    else
        sniprintf(linkText, sizeof(linkText), "%s: %s", STR(link).str(),
                  linkLabel(link));
    items[RowLink].label = linkText;
}

void M17View::bindHost()
{
    const EditRequest &r = uiMemory.edit;
    host.configure(r.work, r.cap, CHARSET_HOST, TextInput::Mode::SingleLine,
                   FONT_SIZE_8PT);
    host.setMultiTap(MTAP_TEXT);
}

void M17View::hostConfirm()
{
    const EditRequest &r = uiMemory.edit;
    strncpy(r.dst, r.work, r.cap - 1);
    r.dst[r.cap - 1] = '\0';
    uiMemory.closeEdit();
    requestSyncRtx();

    endEdit();
}

void M17View::refreshHost()
{
    char *out = values(RowReflector);
    if (editing && (editRow == RowReflector)) {
        /* Half the row is the value's. */
        host.formatWindow(out, VALUE_SIZE,
                          static_cast<uint16_t>(GFX_SCREEN_WIDTH / 2),
                          FONT_SIZE_8PT);
    } else {
        /* A host longer than the value text is cut short, with a mark. */
        const char *text = state.settings.m17_refl_host;
        sniprintf(out, VALUE_SIZE, "%s", text);
        if (strlen(text) >= VALUE_SIZE)
            memcpy(out + VALUE_SIZE - 1 - ELLIPSIS_LEN, "...", ELLIPSIS_LEN);
    }
    listBox.invalidate();
}
#endif

void M17View::announceCursorChar()
{
    if (state.settings.vpLevel >= vpLow)
        vp_announceInputChar(callsign.cursorChar());
}

void M17View::callsignConfirm()
{
    strncpy(state.settings.callsign, callBuf,
            sizeof(state.settings.callsign) - 1);
    state.settings.callsign[sizeof(state.settings.callsign) - 1] = '\0';
    requestSyncRtx();

    endEdit();
}

bool M17View::onEditEvent(const Event &e)
{
#ifdef CONFIG_M17_REFLECTOR
    if (editRow == RowReflector) {
        /* Nothing to edit if the buffer could not be had. */
        if (uiMemory.edit.work == nullptr) {
            endEdit();
            return true;
        }

        switch (host.handleEvent(e, getTick())) {
            case TextInput::KeyResult::Committed:
                hostConfirm();
                break;

            case TextInput::KeyResult::Cancelled:
                uiMemory.closeEdit();
                endEdit();
                break;

            case TextInput::KeyResult::Editing:
                refreshHost();
                break;

            default:
                break;
        }
        return true;
    }

    /* A letter typed on a text keyboard is the module. */
    if ((editRow == RowModule) && (e.kind == EvKind::Char)) {
        const char c =
            static_cast<char>(toupper(static_cast<unsigned char>(e.ch)));
        if ((c >= 'A') && (c < ('A' + MODULE_COUNT))) {
            state.settings.m17_refl_module = c;
            requestSyncRtx();
            endEdit();
        }
        return true;
    }
#endif

    /* CAN is a Stepper, which the base edits. */
    if (editRow != RowCallsign)
        return false;

    switch (callsign.handleEvent(e, getTick())) {
        case TextInput::KeyResult::Committed:
            callsignConfirm();
            break;

        case TextInput::KeyResult::Cancelled:
            endEdit();
            break;

        case TextInput::KeyResult::Editing:
            refreshCustom(RowCallsign, false);
            announceCursorChar();
            break;

        default:
            break;
    }
    return true;
}

} // namespace ortxui
