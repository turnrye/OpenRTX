/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/golay.h"
#include <stdlib.h>

/*
 * Data encoding matrix for Golay(24,12) code with generator polynomial 0xC75
 */
static const uint16_t ENCODE_MATRIX[12] = {
    0x8eb, 0x93e, 0xa97, 0xdc6, 0x367, 0x6cd,
    0xd99, 0x3da, 0x7b4, 0xf68, 0x63b, 0xc75,
};

/*
 * Data decoding matrix for Golay(24,12) code with generator polynomial 0xC75
 */
static const uint16_t DECODE_MATRIX[12] = {
    0xc75, 0x49f, 0x93e, 0x6e3, 0xdc6, 0xf13,
    0xab9, 0x1ed, 0x3da, 0x7b4, 0xf68, 0xa4f,
};

/// Bits in a Golay(24,12) codeword.
#define CODE_BITS 24
/// Least reliable bits flipped in every combination, half the code distance.
#define CHASE_BITS 4
/// Margin the best candidate needs over the runner-up, half a confident bit.
#define MIN_MARGIN 0x7FFFU

static uint16_t checksum(const uint16_t value)
{
    uint16_t sum = 0;

    for (uint8_t i = 0; i < 12; i++) {
        if (value & (1 << i))
            sum ^= ENCODE_MATRIX[i];
    }

    return sum;
}

uint32_t golay24_encode(const uint16_t data)
{
    return ((uint32_t)data << 12) | checksum(data);
}

uint32_t golay24_errors(const uint32_t code)
{
    uint16_t data = code >> 12;
    uint16_t parity = code & 0xFFF;
    uint16_t syndrome = parity ^ checksum(data);

    if (__builtin_popcount(syndrome) <= 3)
        return syndrome;

    for (uint8_t i = 0; i < 12; i++) {
        uint16_t e = 1 << i;
        uint16_t codedError = ENCODE_MATRIX[i];

        if (__builtin_popcount(syndrome ^ codedError) <= 2)
            return ((uint32_t)e << 12) | (syndrome ^ codedError);
    }

    uint16_t invSyndrome = 0;
    for (uint8_t i = 0; i < 12; i++) {
        if (syndrome & (1 << i))
            invSyndrome ^= DECODE_MATRIX[i];
    }

    if (__builtin_popcount(invSyndrome) <= 3)
        return (uint32_t)invSyndrome << 12;

    for (uint8_t i = 0; i < 12; i++) {
        uint16_t e = 1 << i;
        uint16_t codingError = DECODE_MATRIX[i];

        if (__builtin_popcount(invSyndrome ^ codingError) <= 2)
            return ((uint32_t)(invSyndrome ^ codingError) << 12) | e;
    }

    return GOLAY24_UNCORRECTABLE;
}

uint16_t golay24_decode(const uint32_t code)
{
    uint32_t errors = golay24_errors(code);
    if (errors == GOLAY24_UNCORRECTABLE)
        return GOLAY24_FAILED;

    return ((code ^ errors) >> 12) & 0x0FFF;
}

/**
 * Find the least reliable bits of a received word, ties going to the more
 * significant bit.
 *
 * @param rel: reliability of each bit, by bit number.
 * @param weak: bit numbers of the least reliable bits, least reliable first.
 */
static void leastReliable(const uint16_t *rel, uint8_t *weak)
{
    uint32_t taken = 0;

    for (uint8_t k = 0; k < CHASE_BITS; k++) {
        int8_t min = -1;

        for (int8_t bit = CODE_BITS - 1; bit >= 0; bit--) {
            if ((taken & (1UL << bit)) != 0)
                continue;

            if ((min < 0) || (rel[bit] < rel[min]))
                min = bit;
        }

        weak[k] = min;
        taken |= 1UL << min;
    }
}

/**
 * Distance of a candidate codeword from the received soft bits: the summed
 * reliability of the bits it changes.
 *
 * @param diff: bits the candidate changes in the received word.
 * @param rel: reliability of each bit, by bit number.
 * @return the distance.
 */
static uint32_t distance(const uint32_t diff, const uint16_t *rel)
{
    uint32_t dist = 0;

    for (uint8_t bit = 0; bit < CODE_BITS; bit++) {
        if ((diff & (1UL << bit)) != 0)
            dist += rel[bit];
    }

    return dist;
}

uint16_t golay24_softDecode(const uint16_t *soft)
{
    // Hard decisions and their reliability, |2 * soft - 0xFFFF|, by bit
    // number, the first soft bit being the most significant
    uint32_t hard = 0;
    uint16_t rel[CODE_BITS];

    for (uint8_t i = 0; i < CODE_BITS; i++) {
        uint8_t bit = CODE_BITS - 1 - i;
        int32_t centred = (2 * (int32_t)soft[i]) - UINT16_MAX;

        if (centred > 0)
            hard |= 1UL << bit;

        rel[bit] = abs(centred);
    }

    uint8_t weak[CHASE_BITS];
    leastReliable(rel, weak);

    // Try every combination of flips of the weak bits, keeping the closest
    // candidate and the distance of the runner-up
    uint32_t best = 0;
    uint32_t bestDist = UINT32_MAX;
    uint32_t nextDist = UINT32_MAX;

    for (uint8_t pattern = 0; pattern < (1 << CHASE_BITS); pattern++) {
        uint32_t flips = 0;

        for (uint8_t k = 0; k < CHASE_BITS; k++) {
            if ((pattern & (1 << k)) != 0)
                flips |= 1UL << weak[k];
        }

        uint32_t errors = golay24_errors(hard ^ flips);
        if (errors == GOLAY24_UNCORRECTABLE)
            continue;

        uint32_t diff = flips ^ errors;
        uint32_t candidate = hard ^ diff;
        if ((candidate == best) && (bestDist != UINT32_MAX))
            continue;

        uint32_t dist = distance(diff, rel);
        if (dist < bestDist) {
            nextDist = bestDist;
            bestDist = dist;
            best = candidate;
        } else if (dist < nextDist) {
            nextDist = dist;
        }
    }

    // Nothing decodable, or a runner-up too close to tell apart. Without a
    // runner-up nextDist stays at UINT32_MAX and the margin is always large
    // enough; with no candidate at all both distances are UINT32_MAX and the
    // margin is zero.
    if ((nextDist - bestDist) <= MIN_MARGIN)
        return GOLAY24_FAILED;

    return (best >> 12) & 0x0FFF;
}
