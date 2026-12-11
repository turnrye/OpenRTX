/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Trellis.hpp"
#include "protocols/DMR/Bits.hpp"
#include "core/utils.h"
#include <cstring>

using namespace DMR;

constexpr uint8_t Trellis::TRANSITIONS[8][8];
const TrellisCode<8> Trellis::CODE(TRANSITIONS);

/* The dibits fill the information fields of a burst, around its centre. */
static constexpr size_t INFO_HALF_BITS = 98;
static constexpr size_t CENTRE_BITS = 68;

static size_t burstBit(const size_t bit)
{
    return (bit < INFO_HALF_BITS) ? bit : (bit + CENTRE_BITS);
}

static uint8_t getDibit(const uint8_t *burst, const size_t index)
{
    const uint8_t hi = getBit(burst, burstBit(2 * index)) ? 2 : 0;
    const uint8_t lo = getBit(burst, burstBit((2 * index) + 1)) ? 1 : 0;

    return hi | lo;
}

static void setDibit(uint8_t *burst, const size_t index, const uint8_t dibit)
{
    setBit(burst, burstBit(2 * index), (dibit & 2) != 0);
    setBit(burst, burstBit((2 * index) + 1), (dibit & 1) != 0);
}

static uint8_t getTribit(const uint8_t *data, const size_t index)
{
    uint8_t tribit = 0;

    for (size_t b = 0; b < 3; b++)
        tribit = static_cast<uint8_t>(
            (tribit << 1) | (getBit(data, (3 * index) + b) ? 1 : 0));

    return tribit;
}

static void setTribit(uint8_t *data, const size_t index, const uint8_t tribit)
{
    for (size_t b = 0; b < 3; b++)
        setBit(data, (3 * index) + b, ((tribit >> (2 - b)) & 1) != 0);
}

void Trellis::encode(const uint8_t *in, uint8_t *burst)
{
    uint8_t tribits[TrellisCode<8>::SYMBOLS];
    for (size_t i = 0; i < ARRAY_SIZE(tribits); i++)
        tribits[i] = getTribit(in, i);

    uint8_t dibits[TrellisCode<8>::DIBITS];
    CODE.encode(tribits, dibits);

    for (size_t k = 0; k < ARRAY_SIZE(dibits); k++)
        setDibit(burst, k, dibits[k]);
}

int Trellis::decode(const uint8_t *burst, uint8_t *out)
{
    uint8_t dibits[TrellisCode<8>::DIBITS];
    for (size_t k = 0; k < ARRAY_SIZE(dibits); k++)
        dibits[k] = getDibit(burst, k);

    uint8_t tribits[TrellisCode<8>::SYMBOLS];
    const uint32_t cost = CODE.decode(dibits, nullptr, tribits);

    memset(out, 0, DATA_BYTES);
    for (size_t i = 0; i < ARRAY_SIZE(tribits); i++)
        setTribit(out, i, tribits[i]);

    // A hard decision costs SOFT_MAX per bit in error
    return static_cast<int>(cost / TrellisCode<8>::SOFT_MAX);
}
