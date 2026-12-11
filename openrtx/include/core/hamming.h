/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef HAMMING_H
#define HAMMING_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A Hamming code, shortened or extended, given by the syndrome a single
 * error leaves on each of its positions: the data positions first, then the
 * parity positions, whose syndromes are 1, 2, 4... in order. Parity bit j of
 * a codeword is the sum of the data bits whose syndrome has bit j set.
 *
 * A codeword is held in a word, position 0 in bit n - 1 and position n - 1
 * in bit 0: the data bits, then the parity bits.
 */
struct hammingCode {
    const uint8_t *syndromes; ///< Syndrome of an error on each position
    uint8_t n;                ///< Codeword length, at most 32
    uint8_t k;                ///< Data bits
};

/**
 * Encode data with a Hamming code.
 *
 * @param code: the code.
 * @param data: the k data bits, position 0 in the most significant one.
 * @return the n bit codeword.
 */
uint32_t hamming_encode(const struct hammingCode *code, const uint32_t data);

/**
 * Check a codeword and correct it in place.
 *
 * The first two erased positions, if any, are tried first: each alone, then
 * both together, as the error the syndrome shows. Failing that, a single
 * error anywhere is corrected.
 *
 * @param code: the code.
 * @param word: the codeword, corrected in place.
 * @param erasures: the erased positions, as bits of a codeword; 0 for none.
 * @return 1 if bits were corrected, 0 if none needed to be, -EBADMSG if the
 * codeword cannot be corrected, in which case it is left as it was.
 */
int hamming_decode(const struct hammingCode *code, uint32_t *word,
                   const uint32_t erasures);

#ifdef __cplusplus
}
#endif

#endif // HAMMING_H
