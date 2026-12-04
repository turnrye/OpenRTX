/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/Trellis.hpp"

#include <cstring>

using namespace P25;

constexpr uint8_t Trellis::OUTPUT[STATES][STATES];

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

size_t Trellis::deinterleave(const size_t index)
{
    // The coder output is read out in four groups of dibit pairs: pairs 0,
    // 4, 8 ... first, then 1, 5, 9 ..., then 2, 6 ... and 3, 7 ...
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

void Trellis::encode(const uint8_t *in, uint8_t *out)
{
    // The 49 points sent, as dibit pairs, in coder order
    uint8_t points[POINTS];
    uint8_t state = 0;
    for (size_t i = 0; i < POINTS; i++) {
        // The last point flushes the coder with a null dibit
        const uint8_t input = (i < (POINTS - 1)) ? getDibit(in, i) : 0;
        points[i] = OUTPUT[state][input];
        state = input;
    }

    memset(out, 0, BLOCK_BYTES);
    for (size_t k = 0; k < DIBITS; k++) {
        const size_t pos = deinterleave(k);
        const unsigned shift = ((pos % 2) == 0) ? 2 : 0;
        setDibit(out, k, (points[pos / 2] >> shift) & 0x03);
    }
}

void Trellis::decode(const uint8_t *in, uint8_t *out)
{
    decode(in, nullptr, out);
}

void Trellis::decode(const uint8_t *in, const uint8_t *soft, uint8_t *out)
{
    // The 49 points received, as dibit pairs in coder order, and the
    // reliability of their four bits.
    uint8_t points[POINTS] = {};
    uint8_t conf[POINTS][4];
    for (size_t k = 0; k < DIBITS; k++) {
        const size_t pos = deinterleave(k);
        const size_t bit = 2 * (pos % 2);
        const unsigned shift = 2 - bit;
        points[pos / 2] |= static_cast<uint8_t>(getDibit(in, k) << shift);
        conf[pos / 2][bit] = (soft != nullptr) ? soft[2 * k] : SOFT_MAX;
        conf[pos / 2][bit + 1] = (soft != nullptr) ? soft[2 * k + 1] : SOFT_MAX;
    }

    // Survivor of each state: its path metric, and the input that led to
    // it at every step, which is the state itself. A branch bit agreeing
    // with the received one costs its unreliability, a disagreeing one its
    // reliability: a hard decision, every bit at SOFT_MAX, is the Hamming
    // distance scaled by SOFT_MAX.
    uint32_t metric[STATES] = { 0, UINT32_MAX, UINT32_MAX, UINT32_MAX };
    uint8_t from[POINTS][STATES];

    for (size_t i = 0; i < POINTS; i++) {
        uint32_t next[STATES] = { UINT32_MAX, UINT32_MAX, UINT32_MAX,
                                  UINT32_MAX };

        for (uint8_t s = 0; s < STATES; s++) {
            if (metric[s] == UINT32_MAX)
                continue;

            for (uint8_t input = 0; input < STATES; input++) {
                const uint8_t diff = OUTPUT[s][input] ^ points[i];
                uint32_t m = metric[s];
                for (size_t b = 0; b < 4; b++) {
                    const bool flipped = ((diff >> (3 - b)) & 1) != 0;
                    m += flipped ? conf[i][b] : (SOFT_MAX - conf[i][b]);
                }

                if (m < next[input]) {
                    next[input] = m;
                    from[i][input] = s;
                }
            }
        }

        memcpy(metric, next, sizeof(metric));
    }

    // The flush dibit leaves the coder in state 0: trace back from there.
    memset(out, 0, DATA_BYTES);
    uint8_t state = 0;
    for (size_t i = POINTS - 1; i > 0; i--) {
        state = from[i][state];
        setDibit(out, i - 1, state);
    }
}
