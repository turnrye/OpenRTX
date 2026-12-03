/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_PACKETDEFRAMER_H
#define P25_PACKETDEFRAMER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/P25/DataTrellis.hpp"
#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * Result codes returned by PacketDeframer::pushBlock().
 */
enum class DeframerResult {
    IN_PROGRESS,       ///< Block accepted, waiting for more
    COMPLETE,          ///< Last block accepted, packet CRC valid
    ERR_CRC,           ///< Packet complete but CRC check failed
    ERR_OVERFLOW,      ///< Packet would exceed buffer capacity
    ERR_INVALID_FRAME, ///< Bad block CRC, unsupported format or bad shape
    ERR_ENCRYPTED,     ///< Encrypted user data, never decoded
};

/**
 * Deframer for TIA-102.BAAA-B unconfirmed packet data units with enhanced
 * addressing (5.7).
 *
 * Receives the decoded 12-octet information blocks of one PDU in order
 * (header, optional second header, data), verifies the block CRCs as part
 * of the header decode, and verifies the packet CRC when the last data
 * block lands.  Protocol-ID-agnostic: the reassembled payload octets, pad
 * and CRC stripped, are whatever encapsulation the sender used.
 *
 * Confirmed delivery (A/N) is not supported; such headers are rejected as
 * invalid and the unit is dropped. Encrypted user data is rejected as soon
 * as its SAP is known: amateur radio may not decrypt it.
 *
 * Callers must supply the reassembly buffer with init() before the first
 * block; flush() keeps the buffer and starts over at the header.
 */
class PacketDeframer
{
public:
    /**
     * Bind the deframer to a caller-supplied receive buffer.
     *
     * @param buffer:   Writable buffer to assemble the payload into.
     * @param capacity: Size of buffer in bytes (P25_MAX_PACKET_DATA for an
     *                  inbox descriptor).
     * @return zero on success, a negative error code otherwise.
     */
    int init(uint8_t *buffer, size_t capacity);

    /**
     * Reset the deframer state, keeping the bound buffer.
     */
    void reset();

    /**
     * Feed the next decoded 12-octet information block of the unit.
     *
     * @param info: the block, already trellis-decoded by the caller.
     * @return result code indicating reassembly status.
     */
    DeframerResult pushBlock(const uint8_t *info);

    /**
     * @return Payload length after COMPLETE, 0 while assembling.
     */
    size_t length() const
    {
        return payloadLen;
    }

    /**
     * @return The CRC-32 value the completed packet verified against. Two
     *         retransmitted copies of a unit carry it identically; the
     *         receiver uses it to swallow duplicates.
     */
    uint32_t packetCrc() const
    {
        return rxCrc;
    }

    /**
     * @return Source radio ID after COMPLETE (0 when the packet carried no
     *         second header).
     */
    uint32_t sourceId() const
    {
        return src;
    }

    /**
     * @return Destination radio ID after the header block decoded.
     */
    uint32_t destId() const
    {
        return dst;
    }

private:
    /**
     * Shift octets into the window of the last four octets of the data
     * region, where the packet CRC ends up.
     *
     * @param block: octets to shift in.
     * @param len: number of octets.
     */
    void pushTail(const uint8_t *block, size_t len);

    enum class State { HEADER, SECOND_HEADER, DATA };

    uint8_t *buffer = nullptr;       ///< Reassembly buffer
    size_t capacity = 0;             ///< Buffer capacity
    State state = State::HEADER;
    uint8_t blocksLeft = 0;          ///< Data blocks still expected
    uint8_t pad = 0;                 ///< Pad octets at the end of the data
    size_t written = 0;              ///< Payload octets copied so far
    size_t payloadLen = 0;           ///< Payload length, from the header
    uint32_t crcState = crc32Init(); ///< Running packet CRC over data + pad
    uint32_t rxCrc = 0;              ///< CRC the completed packet matched
    uint8_t tail[4] = { 0 };         ///< Last four octets of the data region
    uint32_t src = 0;                ///< Source radio ID (enhanced addressing)
    uint32_t dst = 0;                ///< Destination radio ID
};

} // namespace P25

#endif /* P25_PACKETDEFRAMER_H */
