/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_UIMEMORY_HPP
#define ORTX_UI_UIMEMORY_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/dstar_route.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include "views/ViewId.hpp"
#include "base/UiText.hpp"
#include "core/messages.h"
#include "widgets/Charsets.hpp"
#include "widgets/List.hpp"
#include "widgets/Suggestions.hpp"

namespace ortxui
{

/**
 * Store the result of an edit that offers suggestions.
 *
 * @param text: text typed, without trailing blanks.
 * @param picked: suggestion selected, which wins over the text, or nullptr.
 * @return false to refuse the value and keep the editor open on it.
 */
using EditStore = bool (*)(const char *text, const Suggestions::Entry *picked);

/**
 * Switch an edit that offers suggestions between its two kinds of value,
 * such as a talkgroup and a unit ID.
 *
 * @param alt: the second kind is now edited.
 * @param s: suggestions, to refill for that kind.
 * @param text: text to put the value of that kind the edit starts on in,
 * or nullptr to keep the text typed.
 * @param cap: capacity of text, including the NUL.
 * @return the editor title for that kind.
 */
using EditSwitch = UiText (*)(bool alt, Suggestions &s, char *text,
                              uint16_t cap);

/**
 * A text field the modal editor is working on. The target outlives the views
 * on both sides of the edit: it is a settings field or a buffer owned here.
 */
struct EditRequest {
    UiText title;             ///< Editor title
    char *dst;                ///< Field a commit writes, or nullptr
    char *work;               ///< Working copy, cap bytes on the heap
    const Charset *charset;   ///< Characters the cursor cycles through
    const MultiTapTable *tap; ///< Keypad multi-tap table
    Suggestions *suggest;     ///< Values offered, on the heap, or nullptr
    EditStore store;          ///< Stores a commit in place of dst, or nullptr
    EditSwitch toggle;        ///< Switches the kind of value, or nullptr
    uint32_t picked;          ///< Code point from the picker, 0 if none
    uint16_t cap;             ///< Capacity of dst and work, with the NUL
    uint16_t cursor;          ///< Cursor position in work
    uint16_t topRow;          ///< First visible wrapped row
    int16_t suggestSelected;  ///< Suggestion selected, -1 for the text typed
    uint16_t suggestTop;      ///< First visible suggestion
    uint8_t pickerSelected;   ///< Picker selection
    uint8_t pickerTop;        ///< Picker scroll row
    bool multiline;           ///< Field wraps over several lines
    bool rtx;                 ///< Commit reconfigures the radio
    bool alt;                 ///< The second kind of value is edited
    bool typed;               ///< The text was edited since it was opened
};

/**
 * Message being composed, on the heap while the compose form is open.
 */
struct ComposeDraft {
    char recipient[MSG_ADDR_MAX_LEN]; ///< Recipient, empty for broadcast
    char body[MSG_BODY_MAX_LEN];      ///< Body text
};

/**
 * Bytes holding a view's own edit state, which only that view reads back.
 */
template <size_t N>
struct EditBlob {
    /**
     * Store an edit state.
     *
     * @param v: edit state, plain data.
     */
    template <typename T>
    void put(const T &v)
    {
        static_assert(sizeof(T) <= N, "edit state too large");
        static_assert(std::is_trivially_copyable<T>::value,
                      "edit state must be plain data");
        memcpy(bytes.data(), &v, sizeof(T));
    }

    /**
     * Read back an edit state stored by put().
     *
     * @param v: edit state of the type put() stored.
     */
    template <typename T>
    void get(T &v) const
    {
        static_assert(sizeof(T) <= N, "edit state too large");
        memcpy(&v, bytes.data(), sizeof(T));
    }

    std::array<uint8_t, N> bytes; ///< The stored state
};

/**
 * In-place edit of a view the macro menu replaced, put back when it closes.
 */
struct InlineEdit {
    /**
     * Keep a view's edit state.
     *
     * @param id: view keeping it.
     * @param v: edit state, plain data.
     */
    template <typename T>
    void keep(ViewId id, const T &v)
    {
        state.put(v);
        owner = id;
    }

    /**
     * Take back the edit state a view kept, once.
     *
     * @param id: view taking it.
     * @param v: edit state of the type keep() stored.
     * @return false if the view kept none.
     */
    template <typename T>
    bool take(ViewId id, T &v)
    {
        if (owner != id)
            return false;
        owner = ViewId::Count;
        state.get(v);
        return true;
    }

    static constexpr size_t SIZE = 48; ///< Largest edit state a view keeps

    EditBlob<SIZE> state;              ///< Edit state of the owner
    ViewId owner;                      ///< Its keeper, ViewId::Count if none
};

/**
 * What survives a view being destroyed: list positions, pinned messages, the
 * editor's request and the drafts.
 */
struct UiMemory {
    /** Constructor. */
    UiMemory();

    /** Destructor. */
    ~UiMemory();

    /**
     * Start a compose draft, allocating it if needed.
     *
     * @param recipient: initial recipient, or nullptr for broadcast.
     * @param reply: whether the draft answers a received message.
     * @return false if the draft could not be allocated.
     */
    bool openDraft(const char *recipient, bool reply);

    /** Free the compose draft. */
    void closeDraft();

    /**
     * Ask the text editor to edit a field, allocating its working copy.
     *
     * @param title: editor title.
     * @param dst: field to edit.
     * @param cap: field capacity, including the NUL.
     * @param cs: characters the cursor cycles through.
     * @param tap: keypad multi-tap table.
     * @param multiline: whether the field wraps over several lines.
     * @param rtx: whether a commit reconfigures the radio.
     * @return false if the working copy could not be allocated.
     */
    bool openEdit(const UiText &title, char *dst, uint16_t cap,
                  const Charset &cs, const MultiTapTable &tap, bool multiline,
                  bool rtx);

    /**
     * Ask the text editor for a value it offers suggestions for, allocating
     * its working copy and an empty suggestion table for the caller to fill.
     *
     * @param title: editor title.
     * @param text: value the field starts with.
     * @param cap: field capacity, including the NUL.
     * @param cs: characters the cursor cycles through.
     * @param tap: keypad multi-tap table.
     * @param store: stores the result on commit.
     * @param rtx: whether a commit reconfigures the radio.
     * @return the suggestion table, or nullptr if the editor could not be
     * allocated.
     */
    Suggestions *openPick(const UiText &title, const char *text, uint16_t cap,
                          const Charset &cs, const MultiTapTable &tap,
                          EditStore store, bool rtx);

    /** Free the editor's working copy and suggestions. */
    void closeEdit();

    std::array<ListPos, VIEW_COUNT> lists; ///< List position of each view
    EditRequest edit;                      ///< Text editor request
    InlineEdit inlineEdit; ///< Edit of the view under the macro menu
    ComposeDraft *draft;   ///< Compose draft, nullptr when not composing
    uint32_t inboxPinned;  ///< Sequence pinned in the inbox
    uint32_t messageSeq;   ///< Sequence of the message shown in detail
    int32_t repeaterShift; ///< TX - RX of the repeater left for direct mode
    int16_t messageScroll; ///< Scroll offset of the message body
    uint8_t macroTile;     ///< Macro tile the knob picked
    uint8_t selectedTuner; ///< Tuner the keys act on, from 0
    bool draftReply;       ///< Draft answers a received message
    bool keypadLocked;     ///< Keys are ignored outside the macro menu

    char dstarRepeater[DSTAR_CALL_SIZE]; ///< D-STAR RPT1 kept in direct mode

private:
    /**
     * Free the editor, then allocate its working copy and reset the request.
     *
     * @param title: editor title.
     * @param text: text the working copy starts with.
     * @param cap: capacity of the working copy, including the NUL.
     * @param cs: characters the cursor cycles through.
     * @param tap: keypad multi-tap table.
     * @return false if the working copy could not be allocated.
     */
    bool startEdit(const UiText &title, const char *text, uint16_t cap,
                   const Charset &cs, const MultiTapTable &tap);
};

/** The UI memory. */
extern UiMemory uiMemory;

} // namespace ortxui

#endif /* ORTX_UI_UIMEMORY_HPP */
