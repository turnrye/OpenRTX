/*
 *   Copyright (C) 2015,2016 by Jonathan Naylor G4KLX
 *
 *   SPDX-License-Identifier: GPL-2.0-or-later
 *
 *   This program is free software; you can redistribute it and/or modify
 *   it under the terms of the GNU General Public License as published by
 *   the Free Software Foundation; either version 2 of the License, or
 *   (at your option) any later version.
 *
 *   This program is distributed in the hope that it will be useful,
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *   GNU General Public License for more details.
 *
 *   You should have received a copy of the GNU General Public License
 *   along with this program; if not, write to the Free Software
 *   Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#include "protocols/P25/Hamming.h"
#include "core/hamming.h"

#include <cstddef>
#include <cstdint>

// Syndrome of an error on each position: the column of the parity check
// matrix, parity bit 0 in bit 0.
static constexpr uint8_t SYNDROMES_15_11[] = {
    0xF, 0x7, 0xB, 0x3, 0xD, 0x5, 0x9, 0xE, 0x6, 0xA, 0xC, 0x1, 0x2, 0x4, 0x8,
};

static constexpr uint8_t SYNDROMES_10_6[] = {
    0x7, 0xB, 0xD, 0xE, 0xC, 0x3, 0x1, 0x2, 0x4, 0x8,
};

static const struct hammingCode CODE_15_11 = {
    SYNDROMES_15_11,
    15,
    11,
};

static const struct hammingCode CODE_10_6 = {
    SYNDROMES_10_6,
    10,
    6,
};

static uint32_t pack(const bool *d, const size_t n)
{
    uint32_t word = 0;

    for (size_t i = 0; i < n; i++)
        word = (word << 1) | (d[i] ? 1U : 0U);

    return word;
}

static void unpack(const uint32_t word, bool *d, const size_t n)
{
    for (size_t i = 0; i < n; i++)
        d[i] = ((word >> (n - 1 - i)) & 1U) != 0;
}

static void encode(const struct hammingCode *code, bool *d)
{
    const uint32_t data = pack(d, code->k);

    unpack(hamming_encode(code, data), d, code->n);
}

static bool decode(const struct hammingCode *code, bool *d, const bool *erasure)
{
    const uint32_t erasures = (erasure != NULL) ? pack(erasure, code->n) : 0;
    uint32_t word = pack(d, code->n);

    if (hamming_decode(code, &word, erasures) != 1)
        return false;

    unpack(word, d, code->n);
    return true;
}

void CHamming::encode15113_1(bool *d)
{
    encode(&CODE_15_11, d);
}

bool CHamming::decode15113_1(bool *d)
{
    return decode(&CODE_15_11, d, NULL);
}

bool CHamming::decode15113_1(bool *d, const bool *erasure)
{
    return decode(&CODE_15_11, d, erasure);
}

void CHamming::encode1063(bool *d)
{
    encode(&CODE_10_6, d);
}

bool CHamming::decode1063(bool *d)
{
    return decode(&CODE_10_6, d, NULL);
}

bool CHamming::decode1063(bool *d, const bool *erasure)
{
    return decode(&CODE_10_6, d, erasure);
}
