/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_PACKETFRAMER_H
#define P25_PACKETFRAMER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/P25/DataTrellis.hpp"
#include "protocols/P25/p25.h"
#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * Framer for TIA-102.BAAA-B unconfirmed packet data units with enhanced
 * addressing (5.7): header block with the destination, a second header
 * block with the source, then the data blocks, pad and packet CRC.
 *
 * The framer hands out 12-octet information blocks; Trellis::encode() turns a
 * block into the 98-dibit on-air footprint, and the unit writer interleaves
 * them with the status dibits.
 */
class PacketFramer
{
public:
    /**
     * Prepare the framer for a new packet.
     *
     * Computes the packet CRC over the data and its padding internally;
     * the caller's buffer is not modified and must remain valid until the
     * last block has been consumed.
     *
     * @param buffer:  Application data (at least len bytes).
     * @param len:     Number of data bytes, in [1, P25_MAX_PACKET_DATA].
     * @param srcId:   Source radio ID (goes into the second header).
     * @param dstId:   Destination radio ID or P25_BROADCAST_LLID.
     * @param dho:     Data header offset: octets of encapsulation headers
     *                 in front of the information payload (14 = second
     *                 header + SNDCP for the IP path).
     * @return true if init succeeded, false on invalid input.
     */
    bool init(const uint8_t *buffer, size_t len, uint32_t srcId, uint32_t dstId,
              uint8_t dho = 14);

    /**
     * @return Number of blocks in the packet: the header and the blocks
     *         to follow, second header included.
     */
    size_t totalBlocks() const
    {
        return 1 + btf;
    }

    /**
     * Emit the next 12-octet information block.
     *
     * @param out: Output block.
     * @return true if the block just written is the last one; must not be
     *         called again until init().
     */
    bool nextBlock(uint8_t *out);

private:
    const uint8_t *data = nullptr; ///< Application data
    size_t dataLen = 0;            ///< Length of the application data
    uint32_t src = 0;              ///< Source radio ID
    uint32_t dst = 0;              ///< Destination radio ID
    uint8_t dataHdrOffset = 14;    ///< Data header offset
    uint8_t btf = 0;               ///< Blocks to follow the header
    uint8_t pad = 0;               ///< Pad octets before the packet CRC
    uint8_t index = 0;             ///< Blocks handed out so far
    uint32_t crc = crc32Init();    ///< Packet CRC over data and pad
};

} // namespace P25

#endif /* P25_PACKETFRAMER_H */
