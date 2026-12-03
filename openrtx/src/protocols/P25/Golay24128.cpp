/*
 *   Copyright (C) 2010,2016 by Jonathan Naylor G4KLX
 *   Copyright (C) 2002 by Robert H. Morelos-Zaragoza. All rights reserved.
 *
 *   SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "protocols/P25/Golay24128.h"
#include "protocols/M17/Golay.hpp"

#include <cstdio>
#include <cassert>

#define X22 0x00400000    /* vector representation of X^{22} */
#define X11 0x00000800    /* vector representation of X^{11} */
#define MASK12 0xfffff800 /* auxiliary vector for testing */
#define GENPOL 0x00000c75 /* generator polinomial, g(x) */

static unsigned int get_syndrome_23127(unsigned int pattern)
/*
 * Compute the syndrome corresponding to the given pattern, i.e., the
 * remainder after dividing the pattern (when considering it as the vector
 * representation of a polynomial) by the generator polynomial, GENPOL.
 * In the program this pattern has several meanings: (1) pattern = infomation
 * bits, when constructing the encoding table; (2) pattern = error pattern,
 * when constructing the decoding table; and (3) pattern = received vector, to
 * obtain its syndrome in decoding.
 */
{
    unsigned int aux = X22;

    /* The (23,12) code contract is bits 22..0; anything above has no
     * reduction cursor (aux starts at bit 22) and would spin forever
     * looking for a top bit it can never reach. */
    pattern &= 0x007fffffU;

    if (pattern >= X11) {
        while (pattern & MASK12) {
            while (!(aux & pattern))
                aux = aux >> 1;

            pattern ^= (aux / X11) * GENPOL;
        }
    }

    return pattern;
}

/*
 * The (23,12) code is the (24,12) code of M17 without its overall parity bit:
 * both use the generator polynomial 0xC75 with the data in the upper bits, so
 * the M17 encoder and decoder serve here too, instead of 40 KB of tables.
 */

unsigned int CGolay24128::encode23127(unsigned int data)
{
    // The 23-bit codeword, left-aligned in 24 bits as the callers expect
    return M17::golay24_encode(data) & 0xFFFFFEU;
}

unsigned int CGolay24128::encode24128(unsigned int data)
{
    return M17::golay24_encode(data);
}

unsigned int CGolay24128::decode23127(unsigned int code)
{
    // Extend the word with a bit that makes its weight odd. Every (24,12)
    // codeword has even weight, so a word with up to three errors in its 23
    // bits then lies one or three errors from a codeword, which the (24,12)
    // decoder always corrects: the (23,12) code is perfect.
    code &= 0x007FFFFFU;

    unsigned int odd = (__builtin_popcount(code) & 0x01U) ^ 0x01U;
    uint32_t word = (code << 1) | odd;
    uint32_t errors = M17::Golay24::detectErrors(word);

    return ((word ^ errors) >> 12) & 0x0FFFU;
}

unsigned int CGolay24128::decode23127(unsigned int code,
                                      unsigned int erasureMask, bool *ok)
{
    // Defensive: get_syndrome_23127() cannot terminate on inputs above
    // bit 22 (its reduction cursor shifts past zero looking for a hit).
    // Wire codewords are 23 bits, but never hang on anything else.
    code &= 0x007fffffU;
    erasureMask &= 0x007fffffU;

    if (erasureMask == 0U) {
        if (ok != nullptr)
            *ok = true;
        return decode23127(code);
    }

    // Collect the erasure bit positions.
    unsigned int pos[23];
    unsigned int n = 0U;
    for (unsigned int i = 0U; i < 23U; i++) {
        if ((erasureMask & (1U << i)) != 0U)
            pos[n++] = i;
    }

    // More than six erasures: unique recovery is no longer guaranteed
    // (a weight-7 codeword can hide inside the unknown set). Fall back to
    // the error-only decoder and flag the result.
    if (n > 6U) {
        if (ok != nullptr)
            *ok = false;
        return decode23127(code);
    }

    const unsigned int target = ::get_syndrome_23127(code);

    if (target == 0U) {
        // Already a codeword: with erasures present this means the erased
        // bits happened to agree - accept as is (minimum-weight argument).
        if (ok != nullptr)
            *ok = true;
        return code >> 11;
    }

    // Syndrome of every subset of the erasure positions, built by DP over
    // subsets: syn[S] = syn[S - lowest] XOR syn[lowest]. Linearity of the
    // syndrome makes a subset's syndrome the XOR of its single bits'.
    unsigned int single[6];
    for (unsigned int i = 0U; i < n; i++)
        single[i] = ::get_syndrome_23127(1U << pos[i]);

    unsigned int syn[64];
    unsigned int flip[64];
    syn[0] = 0U;
    flip[0] = 0U;

    const unsigned int count = 1U << n;

    for (unsigned int s = 1U; s < count; s++) {
        unsigned int low = s & (~s + 1U);
        unsigned int idx = 0U;
        while (((1U << idx) & low) == 0U)
            idx++;

        syn[s] = syn[s ^ low] ^ single[idx];
        flip[s] = flip[s ^ low] | (1U << pos[idx]);

        if (syn[s] == target) {
            // code XOR flip[s] has zero syndrome: a codeword agreeing with
            // the received word outside the erasure set. Both this flip and
            // the true error pattern lie inside a set of <= 6 positions,
            // so their XOR - a codeword of weight <= 6 - must be zero:
            // this is the exact transmitted codeword.
            if (ok != nullptr)
                *ok = true;
            return (code ^ flip[s]) >> 11;
        }
    }

    // Hybrid tier: erasures plus errors at unmarked positions are decodable
    // while erasures + 2*errors <= 6. Errors are rare, so scan them in
    // increasing count after the pure-erasure subsets came up empty: any
    // found match is unique within the bound.
    {
        const unsigned int budget = (6U - n) / 2U;

        // unmarked positions
        unsigned int free_[23];
        unsigned int nf = 0U;
        for (unsigned int i = 0U; i < 23U; i++)
            if ((erasureMask & (1U << i)) == 0U)
                free_[nf++] = i;

        if (budget >= 1U) {
            unsigned int fsyn[23];
            for (unsigned int a = 0U; a < nf; a++) {
                fsyn[a] = ::get_syndrome_23127(1U << free_[a]);
                for (unsigned int s = 0U; s < count; s++)
                    if ((syn[s] ^ fsyn[a]) == target) {
                        if (ok != nullptr)
                            *ok = true;
                        return (code ^ flip[s] ^ (1U << free_[a])) >> 11;
                    }
            }

            if (budget >= 2U) {
                for (unsigned int a = 0U; a < nf; a++)
                    for (unsigned int b = a + 1U; b < nf; b++) {
                        const unsigned int pair = fsyn[a] ^ fsyn[b];
                        for (unsigned int s = 0U; s < count; s++)
                            if ((syn[s] ^ pair) == target) {
                                if (ok != nullptr)
                                    *ok = true;
                                return (code ^ flip[s] ^ (1U << free_[a])
                                        ^ (1U << free_[b]))
                                    >> 11;
                            }
                    }
            }
        }
    }

    // Nothing within the erasure+error bound explains the syndrome:
    // flagged fallback to the error-only decoder.
    if (ok != nullptr)
        *ok = false;
    return decode23127(code);
}

unsigned int CGolay24128::decode24128(unsigned int code)
{
    return decode23127(code >> 1);
}

unsigned int CGolay24128::decode24128(unsigned char *bytes)
{
    assert(bytes != NULL);

    unsigned int code = bytes[0U];
    code <<= 8;
    code |= bytes[1U];
    code <<= 8;
    code |= bytes[2U];

    return decode23127(code >> 1);
}
