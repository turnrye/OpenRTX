/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_MOBILE_UPLINK_H
#define TETRA_MOBILE_UPLINK_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>

namespace TETRA
{

/**
 * What a mobile station sends to a trunked cell, as the blocks of the
 * uplink: the mobility management and call control messages of
 * EN 300 392-2 (clauses 14.7 and 16.9), in the basic link of the LLC
 * (clause 21) and the MAC PDUs of the uplink (clause 21.4).
 *
 * The messages go in the acknowledged service of the basic link (BL-DATA),
 * numbered by setNumber(); acknowledge() builds the BL-ACK for what the
 * cell sent in that service.
 *
 * A message goes in a MAC-ACCESS on the control uplink burst when it fits
 * there, which the call control messages do. A longer one starts in a
 * MAC-ACCESS that asks for capacity and goes on in MAC-FRAG and MAC-END on
 * the slots the cell then grants.
 *
 * The blocks are channel coded into the bursts of the uplink by
 * controlBurst(), normalBurst() and trafficBurst(). When they are sent is
 * not decided here: see TETRA::Mobile and docs/tetra.md.
 */
class MobileUplink
{
public:
    static constexpr size_t HALF_BITS = 92;    ///< Bits of an SCH/HU block.
    static constexpr size_t FULL_BITS = 268;   ///< Bits of an SCH/F block.
    static constexpr size_t STOLEN_BITS = 124; ///< Bits of an STCH block.
    static constexpr size_t BLOCKS_MAX = 6;    ///< Blocks of one message.
    static constexpr size_t TEXT_MAX = 120;    ///< Characters of a text.
    static constexpr size_t BURST_BITS = 206;  ///< Bits of a control burst.
    static constexpr size_t NORMAL_BITS = 462; ///< Bits of a normal burst.
    static constexpr size_t SPEECH_BITS = 137; ///< Bits of a speech frame.

    /**
     * One block of the uplink.
     */
    struct Block {
        std::array<uint8_t, FULL_BITS> bits; ///< One bit per element.
        uint16_t length;                     ///< HALF_BITS or FULL_BITS.
    };

    /**
     * Location update types, EN 300 392-2 clause 16.10.35.
     */
    enum class Update : uint8_t {
        ROAMING = 0,  ///< Into a new location area.
        PERIODIC = 2, ///< Periodic.
        ATTACH = 3,   ///< ITSI attach, at power on.
    };

    /**
     * Constructor.
     */
    MobileUplink();

    /**
     * Destructor.
     */
    ~MobileUplink();

    /**
     * Set the identity the messages are sent from.
     *
     * @param issi: individual identity of the station.
     */
    void init(const uint32_t issi);

    /**
     * Set the number the next messages carry in the link, N(S).
     *
     * @param number: zero or one.
     */
    void setNumber(const uint8_t number)
    {
        sendNumber = number & 1;
    }

    /**
     * BL-ACK: acknowledge a message the cell sent in the acknowledged
     * service.
     *
     * @param number: the N(S) of that message.
     * @return number of blocks of the message.
     */
    size_t acknowledge(const uint8_t number);

    /**
     * U-LOCATION UPDATE DEMAND: register with the cell.
     *
     * @param type: kind of update.
     * @return number of blocks of the message.
     */
    size_t locationUpdate(const Update type);

    /**
     * U-ATTACH/DETACH GROUP IDENTITY: attach or detach one group.
     *
     * @param gssi: the group.
     * @param attach: true to attach it, false to detach it.
     * @return number of blocks of the message.
     */
    size_t groupAttachment(const uint32_t gssi, const bool attach);

    /**
     * U-SETUP: ask for a clear speech call, with a request to transmit.
     *
     * @param dst: group or unit called.
     * @param group: true for a group call, false for an individual one.
     * @return number of blocks of the message.
     */
    size_t setup(const uint32_t dst, const bool group);

    /**
     * U-CONNECT: answer an individual call.
     *
     * @param callId: call identifier given by the cell.
     * @return number of blocks of the message.
     */
    size_t connect(const uint16_t callId);

    /**
     * U-TX DEMAND: ask for permission to talk in a call.
     *
     * @param callId: call identifier.
     * @return number of blocks of the message.
     */
    size_t txDemand(const uint16_t callId);

    /**
     * U-TX CEASED: end of a talk.
     *
     * @param callId: call identifier.
     * @return number of blocks of the message.
     */
    size_t txCeased(const uint16_t callId);

    /**
     * U-DISCONNECT: leave or end a call.
     *
     * @param callId: call identifier.
     * @return number of blocks of the message.
     */
    size_t disconnect(const uint16_t callId);

    /**
     * U-STATUS: send a pre-coded status.
     *
     * @param dst: unit or group it is for.
     * @param status: status value.
     * @return number of blocks of the message.
     */
    size_t status(const uint32_t dst, const uint16_t status);

    /**
     * U-SDS-DATA with a text in SDS-TL, asking for a delivery report.
     *
     * @param dst: unit or group it is for.
     * @param text: text in ISO 8859-1, NUL terminated, TEXT_MAX at most.
     * @param reference: message reference, which the report gives back.
     * @return number of blocks of the message.
     */
    size_t text(const uint32_t dst, const char *text, const uint8_t reference);

    /**
     * Build the report that a text was received, U-SDS-DATA with an
     * SDS-REPORT of SDS-TL, for the unit that asked for one.
     *
     * @param dst: unit that sent the text.
     * @param reference: message reference of the text.
     * @return number of blocks.
     */
    size_t report(const uint32_t dst, const uint8_t reference);

    /**
     * Build the acknowledgement of the groups the cell attached or
     * detached, U-ATTACH/DETACH GROUP IDENTITY ACKNOWLEDGEMENT.
     *
     * @return number of blocks.
     */
    size_t groupAck();

    /**
     * A block of the last message built.
     *
     * @param index: its number, below the count the builder returned.
     * @return the block.
     */
    const Block &operator[](const size_t index) const
    {
        return blocks[index];
    }

    /**
     * Channel code a block of HALF_BITS into a control uplink burst.
     *
     * @param block: the block.
     * @param mcc: country code of the cell.
     * @param mnc: network code of the cell.
     * @param colour: colour code of the cell.
     * @param burst: BURST_BITS bits, one per element.
     */
    static void controlBurst(const Block &block, const uint16_t mcc,
                             const uint16_t mnc, const uint8_t colour,
                             uint8_t burst[BURST_BITS]);

    /**
     * The last message as one block for a stolen half slot of the traffic
     * channel, a MAC-DATA on the STCH: how a station that talks signals.
     *
     * @param block: the block, of STOLEN_BITS.
     * @return false if the message does not fit in a half slot.
     */
    bool stolen(Block &block) const;

    /**
     * Channel code a normal uplink burst of traffic whose first half is
     * stolen for signalling; the second keeps one speech frame.
     *
     * @param block: block of STOLEN_BITS for the first half.
     * @param speech: SPEECH_BITS bits of the speech frame.
     * @param mcc: country code of the cell.
     * @param mnc: network code of the cell.
     * @param colour: colour code of the cell.
     * @param burst: NORMAL_BITS bits, one per element.
     */
    static void stealingBurst(const Block &block, const uint8_t *speech,
                              const uint16_t mcc, const uint16_t mnc,
                              const uint8_t colour, uint8_t burst[NORMAL_BITS]);

    /**
     * Channel code a block of FULL_BITS into a normal uplink burst.
     *
     * @param block: the block.
     * @param mcc: country code of the cell.
     * @param mnc: network code of the cell.
     * @param colour: colour code of the cell.
     * @param burst: NORMAL_BITS bits, one per element.
     */
    static void normalBurst(const Block &block, const uint16_t mcc,
                            const uint16_t mnc, const uint8_t colour,
                            uint8_t burst[NORMAL_BITS]);

    /**
     * Channel code two speech frames into a normal uplink burst of traffic.
     *
     * @param first: SPEECH_BITS bits of the first frame.
     * @param second: those of the second.
     * @param mcc: country code of the cell.
     * @param mnc: network code of the cell.
     * @param colour: colour code of the cell.
     * @param burst: NORMAL_BITS bits, one per element.
     */
    static void trafficBurst(const uint8_t *first, const uint8_t *second,
                             const uint16_t mcc, const uint16_t mnc,
                             const uint8_t colour, uint8_t burst[NORMAL_BITS]);

private:
    /**
     * Start a message: the LLC header and the protocol discriminator.
     *
     * @param protocol: MLE protocol discriminator.
     */
    void begin(const uint8_t protocol);

    /**
     * Append bits to the message, most significant first.
     *
     * @param value: the bits.
     * @param width: how many.
     */
    void put(const uint32_t value, const uint8_t width);

    /**
     * Append the called party as a short subscriber identity.
     *
     * @param ssi: the identity.
     */
    void putCalled(const uint32_t ssi);

    /**
     * Split the message into the blocks of the MAC.
     *
     * @return number of blocks.
     */
    size_t finish();

    /**
     * Write the bits common to the MAC PDUs that carry an address.
     *
     * @param block: block to start.
     * @param fill: there are fill bits at its end.
     * @return number of bits written.
     */
    size_t macAddress(Block &block, const bool fill) const;

    /**
     * Copy bits of the message into a block and fill what is left of it.
     *
     * @param block: block to complete.
     * @param at: bits of it already written.
     * @param from: first bit of the message to copy.
     * @param count: number of bits to copy.
     * @param fill: mark the end of the bits copied with a fill bit.
     */
    void payload(Block &block, size_t at, const size_t from, const size_t count,
                 const bool fill) const;

    static constexpr size_t SDU_MAX = 1200;     ///< Bits of a message.
    static constexpr uint8_t PROTO_MM = 1;      ///< Mobility management.
    static constexpr uint8_t PROTO_CMCE = 2;    ///< Call control.
    static constexpr uint8_t LLC_BL_DATA = 1;   ///< Acknowledged data.
    static constexpr uint8_t LLC_BL_ACK = 3;    ///< Acknowledgement.
    static constexpr size_t ACCESS_HEADER = 30; ///< MAC-ACCESS, whole SDU.
    static constexpr size_t ACCESS_FRAG = 36;   ///< MAC-ACCESS, a start.
    static constexpr size_t FRAG_HEADER = 4;    ///< MAC-FRAG.
    static constexpr size_t END_HEADER = 10;    ///< MAC-END.

    std::array<Block, BLOCKS_MAX> blocks;       ///< Blocks of the last message.
    std::array<uint8_t, SDU_MAX> sdu;           ///< The message being built.
    size_t sduBits;                             ///< Its length so far.
    uint32_t issi;                              ///< Our identity.
    uint8_t sendNumber;                         ///< N(S) of the messages.
};

} // namespace TETRA

#endif // TETRA_MOBILE_UPLINK_H
