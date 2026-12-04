/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_RADIOVIEW_HPP
#define ORTX_UI_RADIOVIEW_HPP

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
 * The Settings > Radio screen:
 *  - Callsign: the radio's own, sent as the M17 source, the DMR talker alias
 *    and the sender of a message. Edited in place with the cursor character
 *    in brackets ("W1[A]W"); ENTER stores it, ESC restores it.
 *
 * For the current channel:
 *  - Offset: the TX/RX split. ENTER opens a keypad entry (shown as <N kHz>)
 *    pre-filled with the current split; digits retype it, '*' backspaces,
 *    UP/DOWN or the knob nudge it by the tuning step, ENTER applies it as
 *    tx = rx +/- offset in the current direction, ESC cancels.
 *  - Direction: '+' or '-', flipped by UP/DOWN.
 *  - Step: the tuning step, cycled through freq_steps.
 *
 *  - TX Timeout: the longest a transmission lasts, in every mode, OFF or in
 *    steps of TX_TIMEOUT_STEP_S seconds. A setting, not part of the channel.
 *  - Call Hang: how long a private call session stays up after the last
 *    transmission either way, in steps of CALL_HANG_STEP_S seconds. A
 *    setting, shared by the voice modes.
 *  - Auto Answer: a checkbox; on, a private call to us begins a session.
 *
 * Callsign, Offset and Direction reach the rtx module, as does TX Timeout,
 * so they request an rtx sync; Step only changes the VFO increment, and the
 * call settings are read by the UI.
 */
class RadioView : public SettingsListView
{
public:
    /** Constructor. */
    RadioView() = default;

    /** Destructor. */
    ~RadioView() = default;

    /** Build the rows from the current channel. */
    void build() override;

private:
    /**
     * Callsign and Offset are Custom rows, Auto Answer a Checkbox, the others
     * Steppers.
     */
    RowKind rowKind(uint8_t row) const override;

    /** Render Direction, Step, TX Timeout or Call Hang. */
    void formatValue(uint8_t row, char *out, size_t cap) override;

    /** Flip Direction, cycle Step, or step TX Timeout or Call Hang. */
    void onAdjust(uint8_t row, int8_t dir) override;

    /** Load the callsign editor, or pre-fill the offset entry. */
    void onBeginEdit(uint8_t row) override;

    /** Drive the callsign editor or the offset entry. */
    bool onEditEvent(const Event &e) override;

    /** Render the callsign or the offset, or its editor while it is open. */
    void refreshCustom(uint8_t row, bool speak) override;

    /** Speak Step and the times with their unit, the others as the base. */
    void announceValue(uint8_t row, const UiText &value,
                       vpQueueFlags flags) override;

    /**
     * Speak an offset entry key before it acts: the digit typed, or the one
     * '*' removes.
     *
     * @param keys: keys pressed.
     */
    void announceKey(uint32_t keys);

    /** Store Auto Answer. */
    void onToggle(uint8_t row, bool on) override;

    /** Keep the callsign or the offset being entered. */
    void saveCustom(EditBlob<CUSTOM_EDIT> &e) const override;

    /** Reopen the callsign editor or offset entry kept by saveCustom(). */
    void restoreCustom(const EditBlob<CUSTOM_EDIT> &e) override;

    /** Bind the callsign editor to callBuf. */
    void bindCallsign();

    /** Store the edited callsign and leave the edit. */
    void callsignConfirm();

    /**
     * Drive the callsign editor.
     *
     * @param e: event.
     */
    void callsignEvent(const Event &e);

    /**
     * Drive the offset entry.
     *
     * @param e: event.
     */
    void offsetEvent(const Event &e);

    /** Bind the offset entry to its buffer, emptied. */
    void bindOffset();

    /**
     * Nudge the entered offset by the tuning step.
     *
     * @param dir: +1 up, -1 down.
     */
    void offsetAdjust(int8_t dir);

    /** Apply tx = rx +/- the entered offset, if the radio can tune it. */
    void offsetApply();

    /**
     * Get the entered offset.
     *
     * @return the filled slots read as a decimal, in kHz.
     */
    uint32_t offsetKhz() const;

    /** Rows, top to bottom. */
    enum Row : uint8_t {
        RowCallsign,  ///< The radio's callsign
        RowOffset,    ///< TX/RX split
        RowDirection, ///< Sign of the split
        RowStep,      ///< VFO tuning step
        RowTimeout,   ///< Transmit timeout
        RowCallHang,  ///< Private call hang time
        RowAnswer,    ///< Private call auto-answer
        RowCount,     ///< Number of rows
    };

    static constexpr size_t OFFSET_SIZE = 8; ///< Offset digits and the NUL

    /** A callsign edit kept while the view is destroyed. */
    struct CallsignEdit {
        char text[sizeof(settings_t::callsign)]; ///< Callsign being edited
        uint16_t cursor;                         ///< Cursor position
    };

    /** An offset entry kept while the view is destroyed. */
    struct OffsetEdit {
        char digits[OFFSET_SIZE]; ///< Offset digits
        uint8_t slot;             ///< Cursor slot
        bool negative;            ///< The split is negative
        bool pristine;            ///< The digits are still the pre-fill
    };

    std::array<ListItem, RowCount> items = {};       ///< Rows
    TextInput callsign;                              ///< Field editing callBuf
    TextInput offsetInput;                           ///< Offset keypad entry
    char callBuf[sizeof(settings_t::callsign)] = {}; ///< Callsign being edited
    char offsetBuf[OFFSET_SIZE] = { 0 };             ///< Offset digits, in kHz
    bool offsetNeg = false;     ///< The split is negative (tx < rx)
    bool offsetPristine = true; ///< Pre-filled: the first digit retypes it
};

} // namespace ortxui

#endif /* ORTX_UI_RADIOVIEW_HPP */
