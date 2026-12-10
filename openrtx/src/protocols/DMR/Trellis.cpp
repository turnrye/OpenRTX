/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Trellis.hpp"
#include "protocols/DMR/Bits.hpp"
#include <cstring>

using namespace DMR;

constexpr uint8_t Trellis::OUTPUT[STATES][STATES];
constexpr uint8_t Trellis::POINT_BITS[16];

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

size_t Trellis::deinterleave(const size_t index)
{
    const size_t pair = index / 2;
    size_t group;
    size_t row;

    if (pair < COLUMNS) {
        group = 0;
        row = pair;
    } else {
        group = 1 + ((pair - COLUMNS) / (COLUMNS - 1));
        row = (pair - COLUMNS) % (COLUMNS - 1);
    }

    return (8 * row) + (2 * group) + (index % 2);
}

uint8_t Trellis::pointBits(const uint8_t point)
{
    return POINT_BITS[point];
}

void Trellis::encode(const uint8_t *in, uint8_t *burst)
{
    uint8_t points[POINTS];
    uint8_t state = 0;

    for (size_t i = 0; i < POINTS; i++) {
        // The last point flushes the coder with a null tribit
        const uint8_t input = (i < (POINTS - 1)) ? getTribit(in, i) : 0;
        points[i] = OUTPUT[state][input];
        state = input;
    }

    for (size_t k = 0; k < DIBITS; k++) {
        const size_t pos = deinterleave(k);
        const uint8_t bits = pointBits(points[pos / 2]);
        const uint8_t dibit = ((pos % 2) == 0) ? (bits >> 2) : (bits & 3);
        setDibit(burst, k, dibit);
    }
}

int Trellis::decode(const uint8_t *burst, uint8_t *out)
{
    // The 49 points received, as dibit pairs, in coder order
    uint8_t received[POINTS] = {};
    for (size_t k = 0; k < DIBITS; k++) {
        const size_t pos = deinterleave(k);
        const unsigned shift = ((pos % 2) == 0) ? 2 : 0;
        received[pos / 2] |= static_cast<uint8_t>(getDibit(burst, k) << shift);
    }

    // Survivor of each state: its path metric, and the state it came from
    // at every step; the state is the input that led to it.
    uint16_t metric[STATES];
    uint8_t from[POINTS][STATES];
    for (size_t s = 0; s < STATES; s++)
        metric[s] = (s == 0) ? 0 : UINT16_MAX;

    for (size_t i = 0; i < POINTS; i++) {
        uint16_t next[STATES];
        for (size_t s = 0; s < STATES; s++)
            next[s] = UINT16_MAX;

        for (uint8_t s = 0; s < STATES; s++) {
            if (metric[s] == UINT16_MAX)
                continue;

            for (uint8_t input = 0; input < STATES; input++) {
                const uint8_t diff = pointBits(OUTPUT[s][input]) ^ received[i];
                const uint16_t m = metric[s] + __builtin_popcount(diff);
                if (m < next[input]) {
                    next[input] = m;
                    from[i][input] = s;
                }
            }
        }

        memcpy(metric, next, sizeof(metric));
    }

    // The flush tribit leaves the coder in state 0: trace back from there.
    memset(out, 0, DATA_BYTES);
    uint8_t state = 0;
    for (size_t i = POINTS - 1; i > 0; i--) {
        state = from[i][state];
        setTribit(out, i - 1, state);
    }

    return metric[0];
}
