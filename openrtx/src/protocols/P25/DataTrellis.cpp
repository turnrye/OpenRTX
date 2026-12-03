/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/DataTrellis.hpp"
#include <cstring>
#include <algorithm>

#ifdef CONFIG_P25


using namespace P25;

uint32_t P25::crc32Update(uint32_t state, const uint8_t *data, size_t len)
{
    uint64_t crc = state;
    for (size_t i = 0; i < len; i++) {
        for (unsigned b = 8; b-- > 0;) {
            crc <<= 1;
            if (((crc >> 32) ^ ((data[i] >> b) & 1U)) & 1U)
                crc ^= 0x04C11DB7ULL;
        }
    }
    return static_cast<uint32_t>(crc & 0xFFFFFFFFU);
}

namespace
{

inline unsigned slotOfDibit(const unsigned k)
{
    return (k / 35) * 36 + (k % 35);
}

inline uint8_t slotValue(const uint8_t *unit, unsigned slot)
{
    const unsigned bit = 2 * slot;
    return static_cast<uint8_t>(
        (((unit[bit >> 3] >> (7 - (bit & 7))) & 1U) << 1) |
        ((unit[(bit + 1) >> 3] >> (7 - ((bit + 1) & 7))) & 1U));
}

inline void slotWrite(uint8_t *unit, unsigned slot, uint8_t value)
{
    const unsigned bit = 2 * slot;
    for (unsigned k = 0; k < 2; k++) {
        const unsigned mask = 0x80U >> ((bit + k) & 7U);
        if (((value >> (1 - k)) & 1U) != 0U)
            unit[(bit + k) >> 3] |= mask;
        else
            unit[(bit + k) >> 3] &= static_cast<uint8_t>(~mask);
    }
}

} // namespace

void P25::pduSpreadBlock(uint8_t *unit, size_t blockIndex,
                         const uint8_t *coded)
{
    for (unsigned j = 0; j < PDU_CODED_DIBITS; j++) {
        const unsigned k =
            static_cast<unsigned>(56 + PDU_CODED_DIBITS * blockIndex + j);
        const uint8_t v =
            static_cast<uint8_t>((coded[j >> 2] >> (6 - 2 * (j & 3U))) & 0x03U);
        slotWrite(unit, slotOfDibit(k), v);
    }
}

void P25::pduCollectSoft(const uint8_t *soft, size_t blockIndex, uint8_t *out)
{
    for (unsigned j = 0; j < PDU_CODED_DIBITS; j++) {
        const unsigned k =
            static_cast<unsigned>(56 + PDU_CODED_DIBITS * blockIndex + j);
        const unsigned slot = slotOfDibit(k);
        out[2 * j] = soft[2 * slot];
        out[2 * j + 1] = soft[2 * slot + 1];
    }
}

void P25::pduCollectBlock(const uint8_t *unit, size_t blockIndex,
                          uint8_t *coded)
{
    for (unsigned j = 0; j < PDU_CODED_DIBITS; j++) {
        const unsigned k =
            static_cast<unsigned>(56 + PDU_CODED_DIBITS * blockIndex + j);
        const uint8_t v = slotValue(unit, slotOfDibit(k));
        if ((j & 3U) == 0U)
            coded[j >> 2] = 0;
        coded[j >> 2] |= static_cast<uint8_t>(v << (6 - 2 * (j & 3U)));
    }
}

#endif /* CONFIG_P25 */

