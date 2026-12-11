/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRASIGNAL_H
#define TETRASIGNAL_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

/**
 * Bits of a PDU under construction, one per element.
 */
class TetraBits
{
public:
    /**
     * Append a field.
     *
     * @param value: its value, sent most significant bit first.
     * @param width: its width in bits.
     */
    void put(const uint32_t value, const size_t width);

    /**
     * Append the bits of another PDU.
     *
     * @param other: PDU to append.
     */
    void put(const TetraBits &other);

    /**
     * Fill up to a length: a one, then zeroes.
     *
     * @param end: length to reach, in bits.
     */
    void fillTo(const size_t end);

    std::vector<uint8_t> bits; ///< The bits, 0 or 1.
};

/**
 * Synthetic downlink of a TETRA base station, for the tests of the receive
 * chain: the bits of consecutive time slots, with the synchronisation and
 * system information broadcasts, signalling on the main control channel
 * and speech on a traffic channel. No part of it is a recording.
 *
 * Adapted from the test signal builders of libtetra, by Wojciech Kaczmarski
 * SP5WWP.
 */
class TetraDownlink
{
public:
    /**
     * Constructor.
     *
     * @param mcc: mobile country code of the network.
     * @param mnc: mobile network code.
     * @param colour: colour code of the cell.
     * @param carrier: main carrier number, in the 300 MHz band.
     */
    TetraDownlink(const uint16_t mcc, const uint16_t mnc, const uint8_t colour,
                  const uint16_t carrier);

    /**
     * Destructor.
     */
    ~TetraDownlink();

    /**
     * Put the cell in another band than the 300 MHz one of the tests.
     *
     * @param band: frequency band, in hundreds of MHz.
     * @param offset: offset of the carriers, as the system information
     * codes it: 0 for none, 3 for +12.5 kHz.
     */
    void setBand(const uint8_t band, const uint8_t offset);

    /**
     * Queue an SDS type 4 text message, SDS-TL coded in 7 bit characters.
     *
     * @param dst: called identity.
     * @param src: calling identity.
     * @param text: ASCII text.
     * @param report: the sender asks to be told of its receipt.
     */
    void sdsText(const uint32_t dst, const uint32_t src, const char *text,
                 const bool report = false);

    /**
     * Queue a status message.
     *
     * @param dst: called identity.
     * @param src: calling identity.
     * @param status: pre-coded status.
     */
    void sdsStatus(const uint32_t dst, const uint32_t src,
                   const uint16_t status);

    /**
     * Queue the report of the delivery of a text, in SDS-TL.
     *
     * @param dst: who sent the text.
     * @param src: who it was for.
     * @param reference: message reference of the text.
     * @param status: delivery status, zero if it was received.
     */
    void sdsReport(const uint32_t dst, const uint32_t src,
                   const uint8_t reference, const uint8_t status);

    /**
     * Queue the acceptance of a location update.
     *
     * @param dst: the mobile.
     */
    void locationAccept(const uint32_t dst);

    /**
     * Queue the rejection of a location update.
     *
     * @param dst: the mobile.
     * @param cause: reject cause.
     */
    void locationReject(const uint32_t dst, const uint8_t cause);

    /**
     * Queue the acknowledgement of a group attachment.
     *
     * @param dst: the mobile.
     * @param rejected: true if a group was refused.
     */
    void groupAck(const uint32_t dst, const bool rejected);

    /**
     * Queue a D-NWRK-BROADCAST that tells of one cell around this one,
     * in the same band and network.
     *
     * @param dst: who it is for.
     * @param carrier: main carrier number of the neighbour cell.
     */
    void neighbour(const uint32_t dst, const uint16_t carrier);

    /**
     * Queue a D-ATTACH/DETACH GROUP IDENTITY: the cell gives a mobile a
     * group, or takes it back.
     *
     * @param dst: the mobile.
     * @param gssi: the group.
     * @param detach: the group is taken back.
     */
    void groupAssign(const uint32_t dst, const uint32_t gssi,
                     const bool detach);

    /**
     * Give the call set-ups queued from now on a priority.
     *
     * @param priority: call priority, 0 not defined to 15 emergency.
     */
    void setPriority(const uint8_t priority)
    {
        callPriority = priority;
    }

    /**
     * Queue a demand for authentication.
     *
     * @param dst: the mobile.
     */
    void authenticationDemand(const uint32_t dst);

    /**
     * Queue the D-CALL PROCEEDING that answers a call set-up.
     *
     * @param dst: the calling mobile.
     * @param callId: identifier given to the call.
     */
    void callProceeding(const uint32_t dst, const uint16_t callId);

    /**
     * Queue a D-CONNECT, or the D-CONNECT ACKNOWLEDGE for a called mobile.
     *
     * @param dst: the mobile.
     * @param callId: call identifier.
     * @param acknowledge: true for the acknowledgement.
     */
    void connect(const uint32_t dst, const uint16_t callId,
                 const bool acknowledge);

    /**
     * Send what is addressed to one mobile in the acknowledged service of
     * the link, BL-DATA, numbered in turn.
     *
     * @param issi: the mobile, or zero for none.
     */
    void setAcknowledged(const uint32_t issi);

    /**
     * Set the random access parameters the system information gives for
     * access code A.
     *
     * @param immediate: IMM.
     * @param wait: WT, in frames.
     * @param sendings: Nu.
     * @param longFrame: frame length factor.
     */
    void setAccess(const uint8_t immediate, const uint8_t wait,
                   const uint8_t sendings, const bool longFrame);

    /**
     * Queue an ACCESS-DEFINE for access code A.
     *
     * @param immediate: IMM.
     * @param wait: WT, in frames.
     * @param sendings: Nu.
     * @param longFrame: frame length factor.
     */
    void accessDefine(const uint8_t immediate, const uint8_t wait,
                      const uint8_t sendings, const bool longFrame);

    /**
     * Give the next message queued the allocation of a channel.
     *
     * @param carrier: carrier number of the channel.
     * @param slot: its time slot, 1 to 4.
     * @param marker: usage marker of the traffic.
     */
    void assign(const uint16_t carrier, const uint8_t slot,
                const uint8_t marker);

    /**
     * Queue a BL-ACK.
     *
     * @param dst: the mobile acknowledged.
     * @param number: the N(S) of its message.
     */
    void linkAck(const uint32_t dst, const uint8_t number);

    /**
     * Queue the grant of a slot of the uplink.
     *
     * @param dst: the mobile it is granted to.
     */
    void slotGrant(const uint32_t dst);

    /**
     * Queue a D-TX GRANTED.
     *
     * @param dst: the mobile or the group it is sent to.
     * @param callId: call identifier.
     * @param talker: who may transmit.
     * @param toTalker: true if dst is the talker: granted, else granted to
     * another.
     */
    void txGranted(const uint32_t dst, const uint16_t callId,
                   const uint32_t talker, const bool toTalker);

    /**
     * Queue the set-up of a speech call, with its channel allocation.
     *
     * @param dst: called identity.
     * @param src: calling identity, who transmits first.
     * @param group: group call, else individual.
     * @param callId: call identifier.
     * @param carrier: carrier of the traffic channel.
     * @param slot: its time slot, 1 to 4.
     * @param marker: usage marker of the traffic.
     */
    void setup(const uint32_t dst, const uint32_t src, const bool group,
               const uint16_t callId, const uint16_t carrier,
               const uint8_t slot, const uint8_t marker);

    /**
     * Queue the end of the talker's transmission.
     *
     * @param dst: called identity.
     * @param callId: call identifier.
     */
    void txCeased(const uint32_t dst, const uint16_t callId);

    /**
     * Queue the release of a call.
     *
     * @param dst: called identity.
     * @param callId: call identifier.
     */
    void release(const uint32_t dst, const uint16_t callId);

    /**
     * Queue the end of a call, the end of the transmission then the
     * release, as many times as given. As the unacknowledged basic link of
     * a base station may (EN 300 392-2 V3.8.1, clause 22.2.1.2; N.253 of
     * annex A allows up to 5 repetitions), each repetition goes out once
     * the previous one was sent and some frames later, in blocks of its
     * own. Once, it is txCeased() then release().
     *
     * @param dst: called identity.
     * @param callId: call identifier.
     * @param times: times the end is sent, at least 1.
     */
    void endCall(const uint32_t dst, const uint16_t callId,
                 const uint8_t times);

    /**
     * Send traffic in a time slot from now on, or stop.
     *
     * @param slot: time slot, 1 to 4, or 0 for no traffic.
     * @param marker: usage marker.
     */
    void traffic(const uint8_t slot, const uint8_t marker);

    /**
     * Queue speech for the traffic slots: frames of 137 bits, two per
     * slot. Traffic slots without speech repeat the last frames.
     *
     * @param frame: one bit per element.
     */
    void speech(const uint8_t frame[137]);

    /**
     * Generate time slots.
     *
     * @param count: number of slots.
     */
    void run(const size_t count);

    /**
     * @return the bits generated so far, which are then forgotten.
     */
    std::vector<uint8_t> take();

    /**
     * @return true when all the signalling queued was sent.
     */
    bool idle() const
    {
        return blocks.empty();
    }

    static constexpr size_t SLOT_BITS = 510;   ///< Bits per time slot.
    static constexpr size_t SPEECH_BITS = 137; ///< Bits per speech frame.

private:
    /**
     * Build a channel allocation element.
     *
     * @param carrier: carrier number of the channel.
     * @param slot: its time slot, 1 to 4.
     * @return the element.
     */
    static TetraBits allocation(const uint16_t carrier, const uint8_t slot);

    /**
     * Queue a layer 3 PDU in a block of the control channel of its own.
     *
     * @param dst: identity addressed.
     * @param sdu: the PDU, from the LLC header on.
     * @param allocation: channel allocation element, empty for none.
     * @param marker: usage marker, 0 for none.
     */
    void resource(const uint32_t dst, const TetraBits &sdu,
                  const TetraBits &allocation, const uint8_t marker);

    /**
     * Put the random access parameters in a PDU.
     *
     * @param pdu: the PDU.
     * @param immediate: IMM.
     * @param wait: WT, in frames.
     * @param sendings: Nu.
     * @param longFrame: frame length factor.
     */
    static void putAccess(TetraBits &pdu, const uint8_t immediate,
                          const uint8_t wait, const uint8_t sendings,
                          const bool longFrame);

    /**
     * Generate the next time slot.
     */
    void slot();

    static constexpr uint8_t FIRST_REFERENCE = 7; ///< Of the first text.
    static constexpr size_t SCHF_BITS = 268;      ///< Bits of a full block.
    static constexpr size_t SCHH_BITS = 124;      ///< Bits of a half block.
    static constexpr size_t END_GAP = 4 * 4;      ///< Slots between ends.

    std::deque<std::vector<uint8_t>> blocks;      ///< Blocks waiting.
    std::deque<std::vector<uint8_t>> frames;      ///< Speech frames waiting.
    TetraBits nextAllocation;                     ///< For the next message.
    std::vector<uint8_t> lastFrame;               ///< Speech frame sent last.
    std::vector<uint8_t> out;                     ///< Bits generated.
    uint32_t scrambling;     ///< Scrambler seed of the cell.
    uint32_t acknowledged;   ///< Mobile sent BL-DATA, or 0.
    uint16_t mcc;            ///< Country code.
    uint16_t mnc;            ///< Network code.
    uint16_t carrier;        ///< Main carrier.
    uint8_t colour;          ///< Colour code.
    uint8_t band;            ///< Frequency band, hundreds of MHz.
    uint8_t offset;          ///< Offset of the carriers, as coded.
    uint8_t tn;              ///< Time slot, 1 to 4.
    uint8_t fn;              ///< Frame, 1 to 18.
    uint8_t mn;              ///< Multiframe, 1 to 60.
    uint8_t trafficSlot;     ///< Slot of the traffic, or 0.
    uint8_t trafficMarker;   ///< Its usage marker.
    uint8_t nextMarker;      ///< With nextAllocation.
    uint8_t linkNumber;      ///< N(S) of the next BL-DATA.
    uint8_t accessImmediate; ///< IMM of the cell.
    uint8_t accessWait;      ///< WT of the cell.
    uint8_t accessSendings;  ///< Nu of the cell.
    uint8_t callPriority;    ///< Of the next call set-ups.
    uint8_t textReference;   ///< Of the next text.
    bool accessLong;         ///< Frame length factor.
    bool grant;              ///< Next resource grants a slot.
    bool synced;             ///< A sync burst was sent.
};

/**
 * Collect the slots of libtetra's direct mode scenario generator.
 */
class TetraDirect
{
public:
    /**
     * One slot of the scenario.
     */
    struct Slot {
        std::vector<uint8_t> bits; ///< The burst, 470 bits; empty if idle.
    };

    /**
     * Run libtetra's reference scenario: a group call with 30 frames of
     * traffic, a status and a text message.
     *
     * @param seed: seed of the scenario's generator.
     * @return its slots in order.
     */
    static std::vector<Slot> reference(const uint32_t seed);

    static constexpr size_t REFERENCE_TRAFFIC = 29; ///< Its traffic slots.
    static constexpr size_t BURST_BITS = 470;       ///< Bits of a burst.
    static constexpr size_t GUARD_BITS = 40;        ///< Silence around a burst.
};

#endif /* TETRASIGNAL_H */
