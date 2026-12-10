/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_DATA_TRELLIS_H
#define P25_DATA_TRELLIS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>
#include "protocols/P25/modem/Trellis.hpp"

namespace P25
{

/*
 * Packet data block coding (TIA-102.BAAA-B 6): a 12-octet information block
 * is encoded by the rate 1/2 4-state trellis into 98 interleaved dibits, see
 * Trellis. The same 98-dibit footprint also carries the packet header block
 * and the second header block.
 *
 * The unit itself is a continuous dibit stream — FS, NID, then one 98-dibit
 * block after another — with a status dibit after every 35 information
 * dibits (70 information bits, 7.2), trailing nulls filling up to the last
 * status dibit. The pattern therefore repeats every 36 slots.
 */
static constexpr size_t PDU_INFO_BYTES = Trellis::DATA_BYTES;
static constexpr size_t PDU_CODED_BYTES = Trellis::BLOCK_BYTES;
static constexpr size_t PDU_CODED_DIBITS = 98;

/**
 * Total size of a packet data unit: the continuous unit of FS + NID +
 * (1 + BTF) blocks of its own (voice units keep their own accounting).
 *
 * @param totalBlocks: number of 98-dibit blocks in the unit, header
 *                     included.
 * @return unit size in bytes, status dibits and trailing nulls included.
 *         Always a whole number of bytes: the spec's null padding to the
 *         next status boundary exists to make this so.
 */
constexpr size_t pduUnitBytes(const size_t totalBlocks)
{
    const size_t infoDibits = 56 + PDU_CODED_DIBITS * totalBlocks;
    return 9 * ((infoDibits + 34) / 35);
}

/**
 * Channel slot of an information dibit inside a PDU: one status dibit
 * follows every 35 information dibits, so information dibit k lands in
 * slot (k / 35) * 36 + (k % 35).
 */
constexpr size_t pduBlockStartSlot(const size_t blockIndex)
{
    const size_t k = 56 + PDU_CODED_DIBITS * blockIndex;
    return (k / 35) * 36 + (k % 35);
}

/**
 * Write one coded 98-dibit block into a raw PDU unit, skipping the status
 * dibit slots. The unit buffer must cover pduUnitBytes() bytes; the status
 * dibits themselves are left as-is for the caller (add them once over the
 * whole unit, every 72 bits from bit 70).
 *
 * @param unit: raw unit bitstream (MSB first, dibit slots).
 * @param blockIndex: block position: 0 for the header block.
 * @param coded: the coded block, Trellis::BLOCK_BITS bits, MSB first.
 */
void pduSpreadBlock(uint8_t *unit, size_t blockIndex, const uint8_t *coded);

/**
 * Collect one coded 98-dibit block out of a raw PDU unit.
 *
 * @param unit: raw unit bitstream.
 * @param blockIndex: block position: 0 for the header block.
 * @param coded: the coded block, Trellis::BLOCK_BITS bits, MSB first.
 */
void pduCollectBlock(const uint8_t *unit, size_t blockIndex, uint8_t *coded);

/**
 * Gather the reliabilities belonging to one block's dibit slots, using the
 * same channel-slot walk as pduCollectBlock(), as the bit probabilities
 * Trellis::decode() takes.
 *
 * @param soft:      per-symbol reliabilities, two octets (msb, lsb) per
 *                   symbol slot, as the Demodulator slices them.
 * @param blockIndex: block number in the unit.
 * @param out:       Trellis::BLOCK_BITS octets, one per coded bit, for
 *                   Trellis::decode().
 */
void pduCollectSoft(const uint8_t *soft, size_t blockIndex, uint8_t *out);

/**
 * Packet CRC (TIA-102.BAAA-B 5.3.3): CRC-32 with generator
 * x^32+x^26+x^23+x^22+x^16+x^12+x^11+x^10+x^8+x^7+x^5+x^4+x^2+x+1, initial
 * computation from zero and final inversion, over the message octets MSB
 * first.
 *
 * Update-style so the running value can track a block stream: start from
 * crc32Init(), push the data and pad octets, and place the finalised value
 * in the packet's last four octets.
 */
constexpr uint32_t crc32Init()
{
    return 0;
}

uint32_t crc32Update(uint32_t state, const uint8_t *data, size_t len);

/**
 * Finalise a running CRC-32: the inversion polynomial.
 */
constexpr uint32_t crc32Final(uint32_t state)
{
    return state ^ 0xFFFFFFFFU;
}

} /* P25 */

#endif /* P25_DATA_TRELLIS_H */
