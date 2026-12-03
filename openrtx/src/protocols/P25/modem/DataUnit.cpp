/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Trellis.hpp"
#include "core/crc.h"

using namespace P25;

size_t DataUnit::unitBit(const size_t bit)
{
    return bit + (STATUS_BITS * (bit / MICROSLOT_BITS));
}

size_t DataUnit::symbols(const size_t blocks)
{
    const size_t bits = HEADER_BITS + (blocks * Trellis::BLOCK_BITS);
    const size_t slots = (bits + MICROSLOT_BITS - 1) / MICROSLOT_BITS;
    return (slots * (MICROSLOT_BITS + STATUS_BITS)) / 2;
}

/*
 * The CRC of a block: CRC-CCITT over its first ten octets, inverted, the
 * CRC of the header block of a packet (TIA-102.BAAA-B 5.2, page 24).
 */
static uint16_t blockCrc(const uint8_t *octets, const size_t len)
{
    return crc_ccitt(octets, len) ^ 0xFFFF;
}

bool DataUnit::readBlock(const uint8_t *unit, const size_t index,
                         uint8_t *octets)
{
    uint8_t coded[Trellis::BLOCK_BYTES] = {};
    const size_t start = HEADER_BITS + (index * Trellis::BLOCK_BITS);

    for (size_t i = 0; i < Trellis::BLOCK_BITS; i++) {
        const size_t pos = unitBit(start + i);
        if ((unit[pos / 8] & (0x80 >> (pos % 8))) != 0)
            coded[i / 8] |= 0x80 >> (i % 8);
    }

    Trellis::decode(coded, octets);

    const uint16_t crc = (octets[CRC_OFFSET] << 8) | octets[CRC_OFFSET + 1];
    return crc == blockCrc(octets, CRC_OFFSET);
}

void DataUnit::writeBlock(uint8_t *unit, const size_t index,
                          const uint8_t *octets)
{
    uint8_t block[Trellis::DATA_BYTES];
    for (size_t i = 0; i < CRC_OFFSET; i++)
        block[i] = octets[i];

    const uint16_t crc = blockCrc(block, CRC_OFFSET);
    block[CRC_OFFSET] = crc >> 8;
    block[CRC_OFFSET + 1] = crc & 0xFF;

    uint8_t coded[Trellis::BLOCK_BYTES];
    Trellis::encode(block, coded);

    const size_t start = HEADER_BITS + (index * Trellis::BLOCK_BITS);
    for (size_t i = 0; i < Trellis::BLOCK_BITS; i++) {
        const size_t pos = unitBit(start + i);
        const uint8_t mask = 0x80 >> (pos % 8);
        if ((coded[i / 8] & (0x80 >> (i % 8))) != 0)
            unit[pos / 8] |= mask;
        else
            unit[pos / 8] &= ~mask;
    }
}

bool DataUnit::lastBlock(const uint8_t *octets)
{
    return (octets[0] & LAST_BLOCK) != 0;
}

size_t DataUnit::blocksToFollow(const uint8_t *octets)
{
    return octets[BTF_OCTET] & BTF_MASK;
}
