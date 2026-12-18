/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_TEXTINPUTVIEW_HPP
#define ORTX_UI_TEXTINPUTVIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>
#include "views/View.hpp"
#include "layout/Flex.hpp"
#include "widgets/Label.hpp"
#include "widgets/List.hpp"
#include "widgets/TextInput.hpp"
#include "widgets/Charsets.hpp"
#include "views/UiMemory.hpp"

namespace ortxui
{

/**
 * Full-screen text editor: a title, a scrolling field and a key hint. It edits
 * a working copy of a destination buffer; ENTER writes it back and ESC drops
 * it. The request and the working copy live in UiMemory, so the editor can be
 * destroyed and rebuilt under the character picker or the macro menu.
 *
 * Opened with openPick(), the editor is a picker: a one-line field over a list
 * of suggested values in place of the hint. The keys that type, delete,
 * commit and cancel do what they do in any field. UP, DOWN and the knob move
 * through the list instead, where the field can do without them: with a
 * numeric keypad all three, with arrows but no digits only the knob (UP/DOWN
 * still change the character), and with only a knob none, the list then
 * only showing what matches. The list starts with nothing selected, above
 * its first row; ENTER takes the row selected, or the text typed when there
 * is none. Once the text is edited, the list shows only the suggestions
 * matching it (see Suggestions); a key that edits the text after the list was
 * scrolled drops the selection and edits the text, as if it had not been.
 *
 * A picker over two kinds of value, such as a talkgroup and a unit ID,
 * switches between them with '#', which a number field has no use for, or,
 * on a keypad without '#', a long press of LEFT. The text typed stays; the
 * title and the suggestions follow the kind.
 */
class TextInputView : public View
{
public:
    /** Constructor. */
    TextInputView() = default;

    /** Destructor. */
    ~TextInputView() = default;

    /** Lay out the editor and bind the field to the open request. */
    void build() override;

    /**
     * Configure and prepare the editor. Call this immediately before returning
     * `NavIntent::push(ViewId::TextInput)` from the opener. `dst` holds up to
     * `cap`-1 chars; it is copied into a working buffer and only written back
     * on commit.
     *
     * @param title: editor title.
     * @param dst: destination buffer.
     * @param cap: destination capacity, including the NUL.
     * @param cs: character set for cursor cycling.
     * @param tap: multi-tap table for keypad entry.
     * @param multiline: whether the field wraps over several lines.
     * @param rtx: whether a commit reconfigures the radio.
     * @return false if the working copy could not be allocated (do not push).
     */
    static bool open(const UiText &title, char *dst, uint16_t cap,
                     const Charset &cs, const MultiTapTable &tap,
                     bool multiline, bool rtx);

    /**
     * Configure the editor as a picker over a value with suggestions. Call
     * this immediately before returning `NavIntent::push(ViewId::TextInput)`,
     * and fill the table it returns: the editor shows what it holds.
     *
     * @param title: editor title.
     * @param text: value the field starts with.
     * @param cap: field capacity, including the NUL.
     * @param cs: character set for cursor cycling.
     * @param tap: multi-tap table for keypad entry.
     * @param store: stores the value typed or picked on commit.
     * @param rtx: whether a commit reconfigures the radio.
     * @return the empty suggestion table, or nullptr if the editor could not
     * be allocated (do not push).
     */
    static Suggestions *openPick(const UiText &title, const char *text,
                                 uint16_t cap, const Charset &cs,
                                 const MultiTapTable &tap, EditStore store,
                                 bool rtx);

    /** Keep the cursor and scroll of the edit while destroyed. */
    void save() const override;

    /** Put in the character picked while the editor was destroyed. */
    void onShow() override;

    /** Speak the title. */
    void announce() override;

    /**
     * Edit the field, open the picker on a long digit, or close the editor.
     *
     * @param e: event.
     * @return the navigation intent.
     */
    NavIntent onEvent(const Event &e) override;

    /** The editor types text for as long as it is open. */
    TextEntry textEntry() const override
    {
        return TextEntry::Text;
    }

    /** Screen the editor paints. */
    Screen &screen() override
    {
        return tree;
    }

private:
    /** Bind the field to the request in UiMemory, where it left off. */
    void configureField();

    /**
     * Write the working copy to the destination.
     *
     * @return false if the store refused the value.
     */
    bool commit();

    /** Repaint the field and speak the character under the cursor. */
    void afterEdit();

    /** Show the key hint for the radio's keypad. */
    void refreshHint();

    /**
     * Get the step an event moves the suggestion selection by.
     *
     * @param e: event.
     * @return +1 down, -1 up, 0 if the event is the field's.
     */
    static int8_t suggestionStep(const Event &e);

    /**
     * Move the suggestion selection, stopping above the first row and at the
     * last one.
     *
     * @param dir: +1 down, -1 up.
     */
    void moveSuggestion(int8_t dir);

    /**
     * Show the suggestion selection of the request.
     *
     * @param moved: the selection just moved, so scroll to it and speak it;
     * otherwise put back the scroll position kept.
     */
    void showSuggestion(bool moved);

    /** Show the suggestions matching the text, none selected. */
    void refilter();

    /**
     * Check whether an event switches the kind of value of a picker over
     * two, and swallow the repeats of a long press that did.
     *
     * @param e: event.
     * @param swallow: set if the event is to be ignored.
     * @return true to switch.
     */
    bool switchesKind(const Event &e, bool &swallow);

    /** Switch the kind of value, its title and suggestions. */
    void switchKind();

    Screen tree;      ///< Screen of the editor
    Flex root;        ///< Column of title, field and hint or suggestions
    Label titleLabel; ///< What is being edited
    TextInput field;  ///< The text
    Label hint;       ///< Keys that edit it
    List suggestions; ///< Values a picker offers
    bool kindHeld;    ///< LEFT held since it switched the kind
};

} // namespace ortxui

#endif /* ORTX_UI_TEXTINPUTVIEW_HPP */
