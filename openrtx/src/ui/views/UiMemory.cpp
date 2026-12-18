/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/UiMemory.hpp"
#include "widgets/TextInput.hpp"

#include <cstdlib>
#include <cstring>
#include <new>

namespace ortxui
{

UiMemory uiMemory;

UiMemory::UiMemory() :
    lists(), edit(), inlineEdit(), draft(nullptr), inboxPinned(0),
    messageSeq(0), repeaterShift(0), messageScroll(0), macroTile(0),
    selectedTuner(0), draftReply(false), keypadLocked(false), dstarRepeater()
{
    inlineEdit.owner = ViewId::Count;
}

UiMemory::~UiMemory()
{
    closeDraft();
    closeEdit();
}

bool UiMemory::openDraft(const char *recipient, bool reply)
{
    if (draft == nullptr)
        draft = static_cast<ComposeDraft *>(malloc(sizeof(ComposeDraft)));
    if (draft == nullptr)
        return false;

    memset(draft->recipient, 0, sizeof(draft->recipient));
    if (recipient != nullptr)
        strncpy(draft->recipient, recipient, sizeof(draft->recipient) - 1);
    draft->body[0] = '\0';
    draftReply = reply;
    return true;
}

void UiMemory::closeDraft()
{
    free(draft);
    draft = nullptr;
}

bool UiMemory::openEdit(const UiText &title, char *dst, uint16_t cap,
                        const Charset &cs, const MultiTapTable &tap,
                        bool multiline, bool rtx)
{
    if (!startEdit(title, dst, cap, cs, tap))
        return false;

    edit.dst = dst;
    edit.multiline = multiline;
    edit.rtx = rtx;
    return true;
}

Suggestions *UiMemory::openPick(const UiText &title, const char *text,
                                uint16_t cap, const Charset &cs,
                                const MultiTapTable &tap, EditStore store,
                                bool rtx)
{
    if (!startEdit(title, text, cap, cs, tap))
        return nullptr;

    void *mem = malloc(sizeof(Suggestions));
    if (mem == nullptr) {
        closeEdit();
        return nullptr;
    }

    edit.suggest = new (mem) Suggestions();
    edit.store = store;
    edit.rtx = rtx;
    return edit.suggest;
}

bool UiMemory::startEdit(const UiText &title, const char *text, uint16_t cap,
                         const Charset &cs, const MultiTapTable &tap)
{
    closeEdit();
    edit.work = static_cast<char *>(malloc(cap));
    if (edit.work == nullptr)
        return false;

    strncpy(edit.work, text, cap - 1);
    edit.work[cap - 1] = '\0';

    edit.title = title;
    edit.dst = nullptr;
    edit.store = nullptr;
    edit.toggle = nullptr;
    edit.alt = false;
    edit.typed = false;
    edit.cap = cap;
    edit.charset = &cs;
    edit.tap = &tap;
    edit.multiline = false;
    edit.rtx = false;
    edit.cursor = TextInput::CURSOR_START;
    edit.topRow = 0;
    edit.picked = 0;
    edit.pickerSelected = 0;
    edit.pickerTop = 0;
    edit.suggestSelected = -1;
    edit.suggestTop = 0;
    return true;
}

void UiMemory::closeEdit()
{
    free(edit.work);
    edit.work = nullptr;

    if (edit.suggest != nullptr) {
        edit.suggest->~Suggestions();
        free(edit.suggest);
        edit.suggest = nullptr;
    }
}

} // namespace ortxui
