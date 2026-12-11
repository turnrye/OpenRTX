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
#include "widgets/Suggestions.hpp"

namespace ortxui
{

/**
 * The destination picker: the text editor opened on where a call or a
 * message goes, offering the destinations the radio knows for the operating
 * mode. The field types as the destination always did, a callsign in M17 and
 * a number in DMR and P25; the list below it offers, in order:
 *  - the destinations known for the mode: the one set, the broadcast and
 *    service addresses, the default talkgroup, the codeplug contacts and the
 *    peers of recent messages;
 *  - then the stations heard on the mode, most recently heard first.
 * The list is read once, when the picker opens, so it does not move under
 * the user while new stations are heard.
 */
class DstPicker
{
public:
    /**
     * Open the picker on the destination of an operating mode: the M17
     * destination, the DMR talkgroup or private-call ID, or the P25
     * talkgroup. Picking a DMR talkgroup or station also sets the call type.
     *
     * The P25 picker switches between a talkgroup and a private call (see
     * TextInputView): a talkgroup committed is stored and ends a private call
     * session; a unit ID committed begins one with that unit, on a P25
     * channel, with our unit ID set and the emergency state off. With a
     * session up, the picker opens on its peer.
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
     * Offer the destinations known for an operating mode, then the stations
     * heard on it, most recently heard first.
     *
     * @param s: table to fill, emptied first.
     * @param mode: operating mode.
     */
    static void suggest(Suggestions &s, uint8_t mode);

private:
    /**
     * Open the P25 picker, on the peer of the private call session if one is
     * up, else on the talkgroup.
     *
     * @return false if the picker could not be allocated (do not push).
     */
    static bool openP25();
};

} // namespace ortxui

#endif /* ORTX_UI_DSTPICKER_HPP */
