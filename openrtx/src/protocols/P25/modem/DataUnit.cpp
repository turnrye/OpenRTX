/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Trellis.hpp"
#include "protocols/P25/DataTrellis.hpp"
#include "core/crc.h"

using namespace P25;

size_t DataUnit::symbols(const size_t blocks)
{
    return pduUnitBytes(blocks) * 4;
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
    uint8_t coded[Trellis::BLOCK_BYTES];
    pduCollectBlock(unit, index, coded);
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
    pduSpreadBlock(unit, index, coded);
}

bool DataUnit::lastBlock(const uint8_t *octets)
{
    return (octets[0] & LAST_BLOCK) != 0;
}
