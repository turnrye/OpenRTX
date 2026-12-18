/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Bits.hpp"

bool DMR::getBit(const uint8_t *bits, const size_t pos)
{
    return ((bits[pos / 8] >> (7 - (pos % 8))) & 0x01) != 0;
}

void DMR::setBit(uint8_t *bits, const size_t pos, const bool value)
{
    const uint8_t mask = static_cast<uint8_t>(0x80 >> (pos % 8));

    if (value)
        bits[pos / 8] |= mask;
    else
        bits[pos / 8] &= static_cast<uint8_t>(~mask);
}
