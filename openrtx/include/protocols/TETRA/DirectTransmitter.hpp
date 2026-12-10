/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_DIRECT_TRANSMITTER_H
#define TETRA_DIRECT_TRANSMITTER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

#include "dmo_scenario.h"

namespace TETRA
{

/**
 * Transmit side of TETRA direct mode, down to the bits of each slot: the
 * set-up of a call, its traffic slots with two speech frames each, its end,
 * and short data. It is the calling station of a direct call between two
 * radios, without repeater or gateway, and takes the channel as free.
 *
 * The slots go to a sink in the order they are sent, four to a frame. No
 * radio OpenRTX runs on can modulate them yet, see docs/tetra.md: the class
 * is built for the host only, over the direct mode slot builders that
 * libtetra keeps with its tools, and is proven by giving its slots to the
 * receiver.
 */
class DirectTransmitter
{
public:
    static constexpr size_t SLOT_BITS = 510;   ///< Bits of a slot.
    static constexpr size_t SPEECH_BITS = 137; ///< Bits of a speech frame.

    /**
     * Takes one slot.
     *
     * @param user: pointer given to init().
     * @param bits: the slot, one bit per byte, the burst in its place.
     * @param active: false for a slot in which nothing is sent.
     */
    using Sink = void (*)(void *user, const uint8_t bits[SLOT_BITS],
                          bool active);

    /**
     * Constructor.
     */
    DirectTransmitter();

    /**
     * Destructor.
     */
    ~DirectTransmitter();

    /**
     * Set the station up, at the first slot of a multiframe.
     *
     * @param sink: function taking the slots.
     * @param user: pointer handed to the sink.
     * @param mcc: country code of the station.
     * @param mnc: network code of the station.
     * @param issi: individual identity of the station.
     */
    void init(const Sink sink, void *user, const uint16_t mcc,
              const uint16_t mnc, const uint32_t issi);

    /**
     * Set a speech call up: DM-SETUP in two frames.
     *
     * @param dst: group or unit called.
     * @param group: true for a group call.
     */
    void startCall(const uint32_t dst, const bool group);

    /**
     * Send one frame of the call: a traffic slot with two speech frames.
     * Frame 18, which carries no traffic, is sent before it when it is due.
     *
     * @param first: first speech frame, one bit per byte.
     * @param second: second speech frame.
     */
    void speech(const uint8_t first[SPEECH_BITS],
                const uint8_t second[SPEECH_BITS]);

    /**
     * End the call: DM-TX CEASED in two frames.
     */
    void endCall();

    /**
     * Send a status, in three frames.
     *
     * @param dst: unit or group it is for.
     * @param status: status value.
     */
    void sendStatus(const uint32_t dst, const uint16_t status);

    /**
     * Send a text message, in as many frames as it takes.
     *
     * @param dst: unit or group it is for.
     * @param text: text in ISO 8859-1, NUL terminated, TEXT_MAX at most.
     */
    void sendText(const uint32_t dst, const char *text);

    /**
     * Send nothing for a while, as between a call and a message.
     *
     * @param frames: number of frames.
     */
    void idle(const uint8_t frames);

    static constexpr size_t TEXT_MAX = 120; ///< Characters of a text.

private:
    /**
     * Send a message in slots 1 and 3 of consecutive frames, counting the
     * frames down.
     *
     * @param message: message to send.
     * @param frames: number of frames.
     */
    void repeat(struct scn_msg &message, const uint8_t frames);

    /**
     * Send a frame that tells the channel is occupied in slots 1 and 3.
     */
    void occupiedFrame();

    /**
     * Send idle slots until the first slot of a frame is next.
     */
    void alignFrame();

    static constexpr uint8_t MSG_SETUP = 8;      ///< DM-SETUP.
    static constexpr uint8_t MSG_OCCUPIED = 13;  ///< DM-OCCUPIED.
    static constexpr uint8_t MSG_TX_CEASED = 15; ///< DM-TX CEASED.
    static constexpr uint8_t MSG_SDS = 22;       ///< DM-SDS UDATA.
    static constexpr uint8_t SETUP_FRAMES = 2;
    static constexpr uint8_t CEASED_FRAMES = 2;
    static constexpr uint8_t STATUS_FRAMES = 3;
    static constexpr uint8_t TEXT_HEAD_FRAMES = 2;
    static constexpr uint8_t LAST_FRAME = 18;    ///< Frame without traffic.
    static constexpr uint8_t PRIORITY = 1;       ///< Call priority.
    static constexpr uint8_t CAUSE_END = 1;      ///< Normal end of a talk.
    static constexpr size_t L3_BYTES = 256;      ///< Room for a message.
    static constexpr size_t TCH_BITS = 432;      ///< Bits of a traffic slot.
    static constexpr unsigned SYNC_L3_BITS = 25; ///< Message bits in a sync.
    static constexpr unsigned FRAG_BITS = 264;   ///< In a later fragment.

    struct dmo_scn slots; ///< Slot counter and addresses of the station.
    bool group;           ///< The call in progress is a group call.
};

} // namespace TETRA

#endif // TETRA_DIRECT_TRANSMITTER_H
