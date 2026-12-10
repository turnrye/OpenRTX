/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_MOBILE_TRANSMITTER_H
#define TETRA_MOBILE_TRANSMITTER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <tetra/tetra.h>
#include <cstddef>
#include <cstdint>

#include "protocols/TETRA/Mobile.hpp"

namespace TETRA
{

/**
 * Transmit side of a mobile station on a trunked cell, down to the bits of
 * each burst and the time it is sent at, EN 300 392-2 clauses 7 and 9.
 *
 * The time base is the downlink: the receiver tells which slot is coming in
 * and at which sample it started. The uplink has the same numbering, two
 * slots later. Once per frame the transmitter lets the procedures of the
 * station advance and sends at most one burst:
 * - a control burst, in the first half of the slot, for a random access;
 * - a normal burst for the rest of a long message, in the slot granted;
 * - in a call the station talks in, a normal burst of traffic with two
 *   speech frames, or one whose first half is stolen for a message.
 *
 * Outside a call the slot is that of the main control channel, in a call
 * the one assigned to it. What is simplified is in docs/tetra.md: the
 * access field of the downlink slot is not read, so every frame is taken
 * to allow a random access, and nothing is sent in frame 18 of a call.
 */
class MobileTransmitter
{
public:
    /**
     * Kinds of burst.
     */
    enum class Burst : uint8_t {
        CONTROL,  ///< Control uplink burst, first half of the slot.
        NORMAL,   ///< Normal uplink burst of signalling.
        TRAFFIC,  ///< Normal uplink burst of speech.
        STEALING, ///< The same, its first half stolen for signalling.
    };

    static constexpr size_t BURST_MAX = MobileUplink::NORMAL_BITS;
    static constexpr size_t SPEECH_BITS = MobileUplink::SPEECH_BITS;
    static constexpr size_t GUARD_BITS = 34; ///< Of a slot before a burst.

    /**
     * Takes a burst to send.
     *
     * @param user: pointer given to init().
     * @param kind: kind of burst.
     * @param bits: its bits, one per element, without the guard period.
     * @param count: number of bits.
     * @param slot: number of the uplink slot it goes in.
     * @param start: sample the slot starts at, counted as the receiver
     * counts the samples of the downlink.
     */
    using BurstSink = void (*)(void *user, Burst kind, const uint8_t *bits,
                               size_t count, const struct tetra_time &slot,
                               uint32_t start);

    /**
     * Gives the next encoded speech frames, without waiting for them.
     *
     * @param user: pointer given to init().
     * @param frames: SPEECH_BITS bits each, one per element.
     * @param count: number of frames wanted.
     * @return false if that many are not ready: none is taken then.
     */
    using SpeechSource = bool (*)(void *user, uint8_t *frames, size_t count);

    /**
     * Constructor.
     */
    MobileTransmitter();

    /**
     * Destructor.
     */
    ~MobileTransmitter();

    /**
     * Start over, with no cell.
     *
     * @param issi: individual identity of the station.
     * @param gssi: group to attach to, or zero for none.
     * @param sink: takes the bursts.
     * @param speech: gives the speech frames.
     * @param user: pointer passed to both.
     * @param slotSamples: samples per time slot.
     */
    void init(const uint32_t issi, const uint32_t gssi, const BurstSink sink,
              const SpeechSource speech, void *user,
              const uint32_t slotSamples);

    /**
     * Take an event of the receiver on the downlink of the cell.
     *
     * @param ev: the event.
     */
    void event(const struct tetra_event &ev);

    /**
     * Tell which slot of the downlink is coming in. To be called at least
     * once per slot, after the events of the slots before it.
     *
     * @param time: number of the slot.
     * @param start: sample it started at.
     */
    void slot(const struct tetra_time &time, const uint32_t start);

    /**
     * The downlink was lost: forget its time.
     */
    void lost();

    /**
     * Set the slot of the call the station is in.
     *
     * @param tn: slot 1 to 4, or zero outside a call.
     */
    void setCallSlot(const uint8_t tn)
    {
        callSlot = tn;
    }

    /**
     * @return the procedures of the station.
     */
    Mobile &station()
    {
        return mobile;
    }

    /**
     * @return true while speech is sent: the microphone has to be encoded.
     */
    bool talking() const
    {
        return traffic;
    }

private:
    /**
     * A frame of the uplink starts: send what is due in it.
     *
     * @param time: its slot.
     * @param start: sample that slot starts at.
     */
    void frame(const struct tetra_time &time, const uint32_t start);

    /**
     * Send a burst of the call the station talks in.
     *
     * @param time: its slot.
     * @param start: sample that slot starts at.
     */
    void talk(const struct tetra_time &time, const uint32_t start);

    static constexpr uint16_t FRAMES = 18 * 60;   ///< Before the numbers wrap.
    static constexpr uint8_t CONTROL_FRAME = 18;  ///< No traffic in it.
    static constexpr uint8_t UPLINK_SLOTS = 2;    ///< Uplink after downlink.
    static constexpr uint16_t FRAMES_MISSED = 18; ///< Most made up for.

    Mobile mobile;        ///< Procedures of the station.
    BurstSink sink;       ///< Takes the bursts.
    SpeechSource speech;  ///< Gives the speech frames.
    void *user;           ///< For both.
    uint32_t slotSamples; ///< Samples per time slot.
    size_t nextBlock;     ///< Block of a long message to send next.
    uint16_t lastFrame;   ///< Frame handled last, FRAMES if none.
    uint16_t mcc;         ///< Country code of the cell.
    uint16_t mnc;         ///< Network code of the cell.
    uint8_t colour;       ///< Colour code of the cell.
    uint8_t callSlot;     ///< Slot of the call, or zero.
    bool traffic;         ///< Speech is being sent.
};

} // namespace TETRA

#endif // TETRA_MOBILE_TRANSMITTER_H
