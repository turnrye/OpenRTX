/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_MODEM_DATAUNIT_H
#define P25_MODEM_DATAUNIT_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * Framing of the two data units made of trellis coded blocks: the trunking
 * signalling data unit (TSDU), one to three signalling blocks, the last one
 * flagged; and the packet data unit (PDU), a header block giving the number
 * of blocks that follow it (TIA-102.AABB-B 4.2 and 5, pages 8-13;
 * TIA-102.BAAA-B 5.2 and 5.6, pages 24 and 31; 7.2.4, page 42).
 *
 * The blocks follow the frame sync and the NID, 196 bits each. A status
 * symbol is inserted after every 70 bits from the start of the unit, and the
 * unit is padded to a whole number of these 70-bit micro-slots.
 */
class DataUnit
{
public:
    /**
     * Length of a data unit as sent.
     *
     * @param blocks: data blocks in the unit, header included.
     * @return length in symbols, status symbols included.
     */
    static size_t symbols(const size_t blocks);

    /**
     * Read and decode a block of a data unit.
     *
     * @param unit: the data unit as received, from its frame sync on.
     * @param index: index of the block, 0 for the first one.
     * @param octets: destination, Trellis::DATA_BYTES octets.
     * @return true if the CRC of the block is valid.
     */
    static bool readBlock(const uint8_t *unit, const size_t index,
                          uint8_t *octets);

    /**
     * Encode a block and write it into a data unit.
     *
     * @param unit: the data unit, from its frame sync on.
     * @param index: index of the block, 0 for the first one.
     * @param octets: Trellis::DATA_BYTES octets, the CRC in the last two is
     * computed here.
     */
    static void writeBlock(uint8_t *unit, const size_t index,
                           const uint8_t *octets);

    /**
     * @param octets: a trunking signalling block.
     * @return true if it is the last block of its TSDU.
     */
    static bool lastBlock(const uint8_t *octets);

    /**
     * @param octets: the header block of a PDU.
     * @return the number of blocks that follow it.
     */
    static size_t blocksToFollow(const uint8_t *octets);

    static constexpr size_t MAX_TSBK = 3; ///< Signalling blocks in a TSDU

private:
    /**
     * Position in the unit of a bit, counted without the status symbols.
     *
     * @param bit: bit index, status symbols left out.
     * @return bit index in the unit as sent.
     */
    static size_t unitBit(const size_t bit);

    static constexpr size_t HEADER_BITS = 112;   ///< Frame sync and NID
    static constexpr size_t MICROSLOT_BITS = 70; ///< Bits between statuses
    static constexpr size_t STATUS_BITS = 2;     ///< A status symbol
    static constexpr size_t CRC_OFFSET = 10;     ///< Octets the CRC covers
    static constexpr uint8_t LAST_BLOCK = 0x80;  ///< LB flag of a TSBK
    static constexpr uint8_t BTF_OCTET = 6;      ///< Octet of the BTF
    static constexpr uint8_t BTF_MASK = 0x7F;    ///< Bits of the BTF
};

} /* P25 */

#endif /* P25_MODEM_DATAUNIT_H */
