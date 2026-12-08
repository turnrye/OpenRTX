/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_M17VIEW_HPP
#define ORTX_UI_M17VIEW_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstdint>
#include <cstddef>
#include "views/SettingsListView.hpp"
#include "widgets/TextInput.hpp"
#include "core/state.h"

namespace ortxui
{

/**
 * The Settings > M17 screen:
 *  - Callsign: edited in place with the cursor character in brackets
 *    ("W1[A]W"); ENTER stores it, ESC restores it.
 *  - Meta Txt: ENTER opens the text editor.
 *  - CAN: 0-15, stepped in place.
 *  - CAN RX Check: a checkbox, toggled by ENTER.
 *
 * Callsign, CAN and CAN RX are copied to the radio on an rtx sync, so a change
 * requests one.
 */
class M17View : public SettingsListView
{
public:
    /** Constructor. */
    M17View() = default;

    /** Destructor. */
    ~M17View() = default;

    /** Build the rows from the live settings. */
    void build() override;

private:
    /** Callsign is Custom, Meta an Action, CAN a Stepper, CAN RX a Checkbox. */
    RowKind rowKind(uint8_t row) const override;

    /** Render the CAN. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /** Step the CAN. */
    void onAdjust(uint8_t row, int8_t dir) override;

    /** Apply the CAN RX check. */
    void onToggle(uint8_t row, bool on) override;

    /** Speak the CAN as a number, the other rows as the base does. */
    void announceValue(uint8_t row, const UiText &value,
                       vpQueueFlags flags) override;

    /** Open the meta text editor. */
    NavIntent onActivate(uint8_t row) override;

#ifdef CONFIG_M17_REFLECTOR
    /** Follow the state of the reflector link. */
    void syncFromState(const state_t &s) override;
#endif

    /** Load the callsign or the reflector into its editor. */
    void onBeginEdit(uint8_t row) override;

    /** Drive the callsign and reflector editors; a letter sets the module. */
    bool onEditEvent(const Event &e) override;

    /** The callsign, the reflector and its module are typed as text. */
    TextEntry textEntry() const override;

    /** Render a text row, with its cursor marked while it is edited. */
    void refreshCustom(uint8_t row, bool speak) override;

    /** Keep the text being edited. */
    void saveCustom(EditBlob<CUSTOM_EDIT> &e) const override;

    /** Reopen the text edit kept by saveCustom(). */
    void restoreCustom(const EditBlob<CUSTOM_EDIT> &e) override;

    /** Bind the callsign editor to callBuf. */
    void bindCallsign();

    /** Store the edited callsign and leave the edit. */
    void callsignConfirm();

    /** Speak the character under the cursor. */
    void announceCursorChar();

#ifdef CONFIG_M17_REFLECTOR
    /**
     * Get the name of a state of the reflector link.
     *
     * @param link: an enum reflLinkState.
     * @return the name.
     */
    static const char *linkLabel(uint8_t link);

    /**
     * Show a state of the reflector link in the label of the Link row.
     *
     * @param link: an enum reflLinkState.
     */
    void showLink(uint8_t link);

    /** Bind the reflector editor to the shared edit buffer. */
    void bindHost();

    /** Store the edited reflector and leave the edit. */
    void hostConfirm();

    /** Render the reflector row. */
    void refreshHost();
#endif

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowCallsign,  ///< Source callsign
        RowMeta,      ///< Meta text sent with a transmission
        RowCan,       ///< Channel access number
        RowCanRx,     ///< Receive only the CAN
#ifdef CONFIG_M17_REFLECTOR
        RowReflector, ///< Reflector host
        RowModule,    ///< Reflector module
        RowLink,      ///< Reflector link on or off, with its state
#endif
        RowCount,     ///< Number of rows
    };

    /** A callsign edit kept while the view is destroyed. */
    struct CallsignEdit {
        char text[sizeof(settings_t::callsign)]; ///< Callsign being edited
        uint16_t cursor;                         ///< Cursor position
    };

    std::array<ListItem, RowCount> items = {};       ///< Rows

    char callBuf[sizeof(settings_t::callsign)] = {}; ///< Callsign being edited
    TextInput callsign;                              ///< Field editing callBuf
#ifdef CONFIG_M17_REFLECTOR
    /** A reflector edit kept while the view is destroyed. */
    struct HostEdit {
        uint16_t cursor; ///< Cursor position
    };

    TextInput host;         ///< Field editing the reflector
    char linkText[40] = {}; ///< Label of the Link row, with the link state
    uint8_t shownLink = 0;  ///< Reflector link state the Link row shows
#endif
};

} // namespace ortxui

#endif /* ORTX_UI_M17VIEW_HPP */
