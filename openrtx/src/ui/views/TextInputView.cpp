/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/TextInputView.hpp"
#include "views/PickerView.hpp"
#include "base/Event.hpp"
#include "views/UiMemory.hpp"
#include "base/Keypad.hpp"
#include "base/Layout.hpp"
#include "interfaces/keyboard.h"
#include "interfaces/delays.h"
#include "core/state.h"
#include "core/beeps.h"
#include "core/voicePrompts.h"
#include "core/voicePromptUtils.h"

#include <cstring>

namespace ortxui
{

void TextInputView::build()
{
    const bool regular = (sizeClass() >= SizeClass::Regular);
    const bool pick = (uiMemory.edit.suggest != nullptr);

    root.setArea(screenArea());
    root.setAxis(Axis::Column);
    root.setPadding(regular ? 4 : 2);
    root.setGap(regular ? 3 : 2);

    titleLabel.setColor(Sem::Accent);
    titleLabel.setFont(regular ? FONT_SIZE_8PT : FONT_SIZE_6PT);
    titleLabel.setAlign(TEXT_ALIGN_CENTER);
    titleLabel.setBasis(regular ? 14 : 10);

    configureField();

    root.addChild(&titleLabel);
    root.addChild(&field);
    if (pick) {
        /* One line of text over the suggestions, which take the rest. */
        field.setBasis(
            gfx_getFontHeight(regular ? FONT_SIZE_8PT : FONT_SIZE_6PT));
        suggestions.setContentPad(regular ? 2 : 0);
        suggestions.setGrow(1);
        root.addChild(&suggestions);
    } else {
        field.setGrow(1);
        hint.setColor(Sem::OnSurfaceMuted);
        hint.setFont(regular ? FONT_SIZE_6PT : FONT_SIZE_5PT);
        hint.setAlign(TEXT_ALIGN_CENTER);
        hint.setBasis(regular ? 10 : 8);
        refreshHint();
        root.addChild(&hint);
    }
    tree.addChild(&root);
    root.onLayout();

    tree.markAllDirty();
}

bool TextInputView::open(const UiText &title, char *dst, uint16_t cap,
                         const Charset &cs, const MultiTapTable &tap,
                         bool multiline, bool rtx)
{
    return uiMemory.openEdit(title, dst, cap, cs, tap, multiline, rtx);
}

Suggestions *TextInputView::openPick(const UiText &title, const char *text,
                                     uint16_t cap, const Charset &cs,
                                     const MultiTapTable &tap, EditStore store,
                                     bool rtx)
{
    return uiMemory.openPick(title, text, cap, cs, tap, store, rtx);
}

void TextInputView::configureField()
{
    const EditRequest &r = uiMemory.edit;
    if (r.work == nullptr)
        return;

    titleLabel.setText(r.title);

    const bool regular = (sizeClass() >= SizeClass::Regular);
    const fontSize_t f = regular ? FONT_SIZE_8PT : FONT_SIZE_6PT;
    field.configure(r.work, r.cap, *r.charset,
                    r.multiline ? TextInput::Mode::MultiLine :
                                  TextInput::Mode::SingleLine,
                    f);
    field.setMultiTap(*r.tap);
    field.resume(r.cursor, r.topRow);

    if (r.suggest != nullptr) {
        suggestions.setModel(r.suggest);
        showSuggestion(false);
    }
}

void TextInputView::save() const
{
    uiMemory.edit.cursor = field.cursor();
    uiMemory.edit.topRow = field.topRow();
    uiMemory.edit.suggestTop = suggestions.position().top;
}

void TextInputView::onShow()
{
    /* The picked character replaces the one under the cursor. */
    EditRequest &r = uiMemory.edit;
    if (r.picked != 0) {
        field.putCodePoint(r.picked);
        field.invalidate();
        r.picked = 0;
    }
}

void TextInputView::announce()
{
    vpSay(titleLabel.text());
}

void TextInputView::afterEdit()
{
    field.invalidate();
    if (state.settings.vpLevel >= vpLow)
        vp_announceInputChar(field.cursorChar());
}

void TextInputView::refreshHint()
{
    const bool regular = (sizeClass() >= SizeClass::Regular);

    if (kbdHasNumeric() && kbdSpaceOnHash())
        hint.setText(regular ? STR(hintKeypadSpace) :
                               STR(hintKeypadSpaceShort));
    else if (kbdHasNumeric())
        hint.setText(regular ? STR(hintKeypadClear) :
                               STR(hintKeypadClearShort));
    else if (kbdHasArrows())
        hint.setText(regular ? STR(hintArrows) : STR(hintArrowsShort));
    else
        hint.setText(STR(hintKnob));
}

bool TextInputView::commit()
{
    const EditRequest &r = uiMemory.edit;
    if (r.store != nullptr) {
        const Suggestions::Entry *picked = nullptr;
        if ((r.suggest != nullptr) && (r.suggestSelected >= 0))
            picked = r.suggest->shown(static_cast<uint16_t>(r.suggestSelected));
        if (!r.store(r.work, picked))
            return false;
    } else {
        strncpy(r.dst, r.work, r.cap - 1);
        r.dst[r.cap - 1] = '\0';
    }
    if (r.rtx)
        requestSyncRtx();
    return true;
}

int8_t TextInputView::suggestionStep(const Event &e)
{
    /* The knob moves through the list unless it is the only editing key;
     * UP/DOWN do only where the digits type the text. */
    if (e.kind == EvKind::Encoder)
        return (kbdHasNumeric() || kbdHasArrows()) ? e.encoder : 0;

    if (!kbdHasNumeric()
        || ((e.kind != EvKind::Key) && (e.kind != EvKind::KeyRepeat)))
        return 0;
    if ((e.keys & KEY_DOWN) != 0u)
        return +1;
    if ((e.keys & KEY_UP) != 0u)
        return -1;
    return 0;
}

void TextInputView::moveSuggestion(int8_t dir)
{
    EditRequest &r = uiMemory.edit;
    const int16_t last = static_cast<int16_t>(r.suggest->rowCount() - 1);
    int16_t sel = static_cast<int16_t>(r.suggestSelected + dir);
    if (sel < -1)
        sel = -1;
    if (sel > last)
        sel = last;
    if (sel == r.suggestSelected)
        return;

    r.suggestSelected = sel;
    showSuggestion(true);
}

void TextInputView::showSuggestion(bool moved)
{
    const EditRequest &r = uiMemory.edit;
    if (r.suggestSelected < 0) {
        /* Above the first row: the list shows its top, nothing selected. */
        suggestions.setSelectable(false);
        suggestions.setPosition({ 0, 0 });
        if (moved)
            vpSay(UiText(r.work));
        return;
    }

    const uint16_t sel = static_cast<uint16_t>(r.suggestSelected);
    suggestions.setSelectable(true);
    if (!moved) {
        suggestions.setPosition({ sel, r.suggestTop });
        return;
    }

    suggestions.setSelected(sel, false);
    suggestions.invalidate();
    suggestions.announceSelection();
}

void TextInputView::refilter()
{
    EditRequest &r = uiMemory.edit;
    r.suggestSelected = -1;
    r.suggestTop = 0;
    r.suggest->filter(r.work);
    suggestions.setModel(r.suggest);
    showSuggestion(false);
}

NavIntent TextInputView::onEvent(const Event &e)
{
    const bool pick = (uiMemory.edit.suggest != nullptr);

    /* A long press of a digit opens the character picker, whose choice then
     * replaces the letter the press typed. A picker's value is a callsign or
     * a number, which the keypad types in full. */
    if (!pick && (e.kind == EvKind::KeyLong)
        && ((e.keys & KBD_NUM_MASK) != 0u)) {
        PickerView::open();
        return NavIntent::push(ViewId::Picker);
    }

    if (pick) {
        const int8_t step = suggestionStep(e);
        if (step != 0) {
            moveSuggestion(step);
            return NavIntent::none();
        }
    }

    switch (field.handleEvent(e, getTick())) {
        case TextInput::KeyResult::Committed:
            if (!commit()) {
                /* Refused: keep editing the value. */
                vp_beep(BEEP_REFUSED, LONG_BEEP);
                return NavIntent::none();
            }
            uiMemory.closeEdit();
            return NavIntent::pop();

        case TextInput::KeyResult::Cancelled:
            uiMemory.closeEdit();
            return NavIntent::pop();

        case TextInput::KeyResult::Editing:
            if (pick)
                refilter();
            afterEdit();
            break;

        default:
            break;
    }
    return NavIntent::none();
}

} // namespace ortxui
