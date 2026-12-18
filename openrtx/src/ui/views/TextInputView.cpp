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

/** Largest text of a picker over two kinds of value, with the NUL. */
static constexpr uint16_t KIND_TEXT_CAP = 16;

void TextInputView::build()
{
    const bool regular = (sizeClass() >= SizeClass::Regular);
    const bool pick = (uiMemory.edit.suggest != nullptr);

    kindHeld = false;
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
        /* The hint names keypad keys, which a text keyboard replaces. */
        if (!hasTextKeyboard())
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

bool TextInputView::switchesKind(const Event &e, bool &swallow)
{
    swallow = false;
    if (uiMemory.edit.toggle == nullptr)
        return false;

    if (kbdHasNumeric())
        return (e.kind == EvKind::Key) && ((e.keys & KEY_HASH) != 0u);

    /* The press moved the cursor; the long press switches, its repeats do
     * nothing until LEFT is released. */
    if (e.kind == EvKind::Key)
        kindHeld = false;
    if ((e.kind == EvKind::KeyLong) && ((e.keys & KEY_LEFT) != 0u)) {
        kindHeld = true;
        return true;
    }
    swallow = kindHeld && (e.kind == EvKind::KeyRepeat);
    return false;
}

void TextInputView::switchKind()
{
    /* Text typed stays; the value the editor opened on is not of the other
     * kind, so it gives way to the one that kind starts on. */
    EditRequest &r = uiMemory.edit;
    r.alt = !r.alt;
    r.title = r.toggle(r.alt, *r.suggest, r.typed ? nullptr : r.work, r.cap);
    titleLabel.setText(r.title);
    titleLabel.invalidate();
    if (r.typed) {
        refilter();
    } else {
        r.cursor = 0;
        r.topRow = 0;
        r.suggestSelected = -1;
        r.suggestTop = 0;
        configureField();
        field.invalidate();
    }
    announce();
}

NavIntent TextInputView::onEvent(const Event &e)
{
    const bool pick = (uiMemory.edit.suggest != nullptr);

    bool swallow = false;
    if (pick && switchesKind(e, swallow)) {
        switchKind();
        return NavIntent::none();
    }
    if (swallow)
        return NavIntent::none();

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

    /* In a picker over two kinds, note whether the text was typed: a move
     * of the cursor is no typing. */
    EditRequest &r = uiMemory.edit;
    char before[KIND_TEXT_CAP];
    const bool track = (r.toggle != nullptr) && !r.typed
                    && (r.cap <= sizeof(before));
    if (track)
        memcpy(before, r.work, r.cap);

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
            if (track && (strncmp(before, r.work, r.cap) != 0))
                r.typed = true;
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
