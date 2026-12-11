/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/Trellis.hpp"
#include "core/utils.h"

#include <cstring>

using namespace P25;

constexpr uint8_t Trellis::TRANSITIONS[4][4];
const TrellisCode<4> Trellis::CODE(TRANSITIONS);

static uint8_t getDibit(const uint8_t *bits, const size_t index)
{
    return (bits[index / 4] >> (6 - (2 * (index % 4)))) & 0x03;
}

static void setDibit(uint8_t *bits, const size_t index, const uint8_t dibit)
{
    const unsigned shift = 6 - (2 * (index % 4));
    bits[index / 4] &= static_cast<uint8_t>(~(0x03 << shift));
    bits[index / 4] |= static_cast<uint8_t>(dibit << shift);
}

void Trellis::encode(const uint8_t *in, uint8_t *out)
{
    uint8_t symbols[TrellisCode<4>::SYMBOLS];
    for (size_t i = 0; i < ARRAY_SIZE(symbols); i++)
        symbols[i] = getDibit(in, i);

    uint8_t dibits[TrellisCode<4>::DIBITS];
    CODE.encode(symbols, dibits);

    memset(out, 0, BLOCK_BYTES);
    for (size_t k = 0; k < ARRAY_SIZE(dibits); k++)
        setDibit(out, k, dibits[k]);
}

void Trellis::decode(const uint8_t *in, uint8_t *out)
{
    decode(in, nullptr, out);
}

void Trellis::decode(const uint8_t *in, const uint8_t *soft, uint8_t *out)
{
    uint8_t dibits[TrellisCode<4>::DIBITS];
    for (size_t k = 0; k < ARRAY_SIZE(dibits); k++)
        dibits[k] = getDibit(in, k);

    uint8_t symbols[TrellisCode<4>::SYMBOLS];
    CODE.decode(dibits, soft, symbols);

    memset(out, 0, DATA_BYTES);
    for (size_t i = 0; i < ARRAY_SIZE(symbols); i++)
        setDibit(out, i, symbols[i]);
}
