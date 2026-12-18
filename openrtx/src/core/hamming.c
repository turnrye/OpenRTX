/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/hamming.h"
#include <stddef.h>
#include <errno.h>

/* Bit of a codeword holding a position */
static uint32_t positionBit(const struct hammingCode *code, const size_t pos)
{
    return 1U << (code->n - 1 - pos);
}

static uint8_t syndrome(const struct hammingCode *code, const uint32_t word)
{
    uint8_t syndrome = 0;

    for (size_t i = 0; i < code->n; i++) {
        if ((word & positionBit(code, i)) != 0)
            syndrome ^= code->syndromes[i];
    }

    return syndrome;
}

/*
 * Positions, among the first two erased, whose errors leave the syndrome:
 * as codeword bits, 0 if none do.
 */
static uint32_t erasedError(const struct hammingCode *code,
                            const uint32_t erasures, const uint8_t syndrome)
{
    uint32_t first = 0;
    uint8_t firstSyndrome = 0;

    for (size_t i = 0; i < code->n; i++) {
        const uint32_t bit = positionBit(code, i);

        if ((erasures & bit) == 0)
            continue;

        if (code->syndromes[i] == syndrome)
            return bit;

        if (first == 0) {
            first = bit;
            firstSyndrome = code->syndromes[i];
            continue;
        }

        // The second erasure alone has been tried, now try both
        if ((firstSyndrome ^ code->syndromes[i]) == syndrome)
            return first | bit;

        break;
    }

    return 0;
}

uint32_t hamming_encode(const struct hammingCode *code, const uint32_t data)
{
    const size_t parityBits = code->n - code->k;
    uint32_t word = data << parityBits;
    const uint8_t parity = syndrome(code, word);

    for (size_t j = 0; j < parityBits; j++) {
        if ((parity & (1U << j)) != 0)
            word |= positionBit(code, code->k + j);
    }

    return word;
}

int hamming_decode(const struct hammingCode *code, uint32_t *word,
                   const uint32_t erasures)
{
    const uint8_t s = syndrome(code, *word);
    uint32_t error;

    if (s == 0)
        return 0;

    error = erasedError(code, erasures, s);
    if (error != 0) {
        *word ^= error;
        return 1;
    }

    for (size_t i = 0; i < code->n; i++) {
        if (code->syndromes[i] == s) {
            *word ^= positionBit(code, i);
            return 1;
        }
    }

    return -EBADMSG;
}
