/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_DSTPICKER_HPP
#define ORTX_UI_DSTPICKER_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>
#include "base/UiText.hpp"
#include "widgets/Suggestions.hpp"

namespace ortxui
{

/**
 * The destination picker: the text editor opened on where a call or a
 * message goes, offering the destinations the radio knows for the operating
 * mode. The field types as the destination always did, a callsign in M17
 * and D-STAR and a number in DMR and P25; the list below it offers, in
 * order:
 *  - the destinations known for the mode: the one set, the broadcast and
 *    service addresses, the default talkgroup, the codeplug contacts and the
 *    peers of recent messages;
 *  - the stations heard on the mode (Last Heard), most recently heard first;
 *  - what the sources a feature registered offer (see Source), such as the
 *    APRS stations heard.
 * The list is read once, when the picker opens, so it does not move under
 * the user while new stations are heard.
 */
class DstPicker
{
public:
    /** What a picker is opened on. */
    enum class Field : uint8_t {
        Destination, ///< Where a call goes
        Recipient,   ///< Where a message goes
        Repeater,    ///< A repeater, as D-STAR's RPT1 names it
    };

    /**
     * A source of suggestions a feature adds to every picker, such as the
     * stations an APRS receiver heard. It offers what it knows for the field
     * and operating mode, after the picker's own suggestions, with
     * Suggestions::add(), which drops what is offered already.
     */
    struct Source {
        /**
         * Offer values.
         *
         * @param s: suggestions to add to.
         * @param mode: operating mode, enum opmode.
         * @param field: what the picker is opened on.
         */
        void (*suggest)(Suggestions &s, uint8_t mode, Field field);
    };

    /** Most sources registered. */
    static constexpr uint8_t SOURCES_MAX = 4;

    /**
     * Register a source of suggestions, kept for as long as the firmware
     * runs. Called once by the feature at its start, from the UI thread.
     *
     * @param src: source, kept by the caller.
     * @return false if SOURCES_MAX sources are registered already.
     */
    static bool addSource(const Source *src);

    /**
     * Open the picker on the destination of an operating mode: the M17
     * destination, the DMR talkgroup or private-call ID, the P25 talkgroup,
     * or the D-STAR UR. The DMR picker switches between a talkgroup and a
     * private call with # (see TextInputView); a talkgroup or station picked
     * also sets the call type.
     * Call this immediately before returning
     * `NavIntent::push(ViewId::TextInput)`.
     *
     * @param mode: operating mode.
     * @return false if the mode has no destination or the picker could not
     * be allocated (do not push).
     */
    static bool open(uint8_t mode);

    /**
     * Open the picker on the recipient of the message being composed, with
     * the destinations of the operating mode. A DMR talkgroup picked is
     * addressed as a group; P25 offers the broadcast unit ID instead of
     * talkgroups, since P25 text is addressed to units.
     *
     * @return false if the picker could not be allocated (do not push).
     */
    static bool openRecipient();

    /**
     * Open the picker on a callsign field of any feature, such as the
     * recipient of an APRS message or D-STAR's RPT1: the field's text, the
     * stations heard on the mode and what the sources offer for the field.
     *
     * @param title: editor title.
     * @param dst: the field, written on commit.
     * @param cap: its capacity, with the NUL.
     * @param mode: operating mode the callsigns are heard on.
     * @param field: what the field is, for the sources.
     * @return false if the picker could not be allocated (do not push).
     */
    static bool openCallsign(const UiText &title, char *dst, uint16_t cap,
                             uint8_t mode, Field field);

    /**
     * Offer the destinations known for an operating mode, then the stations
     * heard on it, most recently heard first, then the sources'.
     *
     * @param s: table to fill, emptied first.
     * @param mode: operating mode.
     */
    static void suggest(Suggestions &s, uint8_t mode);
};

} // namespace ortxui

#endif /* ORTX_UI_DSTPICKER_HPP */
