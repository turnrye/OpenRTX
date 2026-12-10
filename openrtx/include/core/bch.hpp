/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef BCH_H
#define BCH_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cerrno>
#include <cstdint>

/**
 * A binary BCH code of length Field::ORDER, at most 63, with a systematic
 * encoder and a hard decision decoder: syndromes, Berlekamp-Massey and a
 * Chien search.
 *
 * A code word is a polynomial c(x) = x^(N - K) i(x) + b(x), bit d of the
 * word the coefficient of x^d: the K information bits are the degrees
 * N - K to N - 1, the parity bits b(x) the degrees below.
 *
 * @tparam Field: the GaloisField the generator's roots are in.
 * @tparam K: information bits.
 * @tparam T: errors the code corrects; the roots of the generator are
 * alpha^1 to alpha^(2T).
 * @tparam GENERATOR: the generator polynomial, bit d the coefficient of
 * x^d, of degree N - K.
 */
template <class Field, unsigned K, unsigned T, uint64_t GENERATOR>
class Bch
{
public:
    static constexpr unsigned N = Field::ORDER; ///< Bits of a code word.

    static_assert(N <= 63, "Code words must fit in 64 bits");
    static_assert((K > 0) && (K < N), "A code word must carry parity");
    static_assert((GENERATOR >> (N - K)) == 1,
                  "The generator must have degree N - K");

    /**
     * Encode information bits.
     *
     * @param info: the K information bits.
     * @return the code word.
     */
    static uint64_t encode(const uint64_t info)
    {
        const uint64_t poly = (info & ((1ULL << K) - 1)) << (N - K);

        // Remainder of x^(N - K) i(x) modulo g(x)
        uint64_t rem = poly;
        for (unsigned d = N - 1; d >= N - K; d--) {
            if (((rem >> d) & 1) != 0)
                rem ^= GENERATOR << (d - (N - K));
        }

        return poly | rem;
    }

    /**
     * Correct a code word in place, up to T errors.
     *
     * @param word: the received word, bits N and up are ignored.
     * @return the number of errors corrected, or -EBADMSG if the word is
     * past the reach of the code, word then left as it was.
     */
    static int decode(uint64_t &word)
    {
        uint8_t synd[(2 * T) + 1];
        if (syndromes(word, synd) == false)
            return 0;

        uint8_t sigma[(2 * T) + 2];
        const unsigned L = locator(synd, sigma);
        if (L > T)
            return -EBADMSG;

        // Chien search: sigma(alpha^-j) == 0 marks an error at degree j.
        // reg[i] is the logarithm of the term of degree i at alpha^-j.
        uint8_t reg[T + 1];
        for (unsigned i = 1; i <= L; i++)
            reg[i] = Field::log(sigma[i]);

        uint64_t errors = 0;
        unsigned found = 0;
        for (unsigned j = 0; j < N; j++) {
            uint8_t value = sigma[0];
            for (unsigned i = 1; i <= L; i++) {
                if (reg[i] == Field::LOG_ZERO)
                    continue;

                value ^= Field::expReduced(reg[i]);
                reg[i] = (reg[i] >= i) ? (reg[i] - i) : (reg[i] + N - i);
            }

            if (value == 0) {
                errors |= 1ULL << j;
                found += 1;
            }
        }

        if (found != L)
            return -EBADMSG;

        word ^= errors;
        return static_cast<int>(found);
    }

private:
    static constexpr uint64_t MASK = (1ULL << N) - 1; ///< Bits of a word.

    /**
     * Syndromes S_1 to S_2T of a received word: the odd ones evaluated at
     * the bits set, each even one the square of the one of half its index,
     * as the code is binary.
     *
     * @param word: the received word.
     * @param synd: the syndromes, synd[i] being S_i.
     * @return false if they are all zero, the word a code word.
     */
    static bool syndromes(const uint64_t word, uint8_t *synd)
    {
        uint8_t degrees[N];
        unsigned count = 0;
        for (unsigned half = 0; half < 2; half++) {
            uint32_t bits = static_cast<uint32_t>(word >> (32 * half));
            if (half == 1)
                bits &= static_cast<uint32_t>(MASK >> 32);

            while (bits != 0) {
                const unsigned bit = __builtin_ctz(bits);
                degrees[count] = static_cast<uint8_t>((32 * half) + bit);
                count += 1;
                bits &= bits - 1;
            }
        }

        bool nonZero = false;
        for (unsigned i = 1; i <= (2 * T); i++) {
            uint8_t s = 0;
            if ((i % 2) == 0) {
                s = Field::mul(synd[i / 2], synd[i / 2]);
            } else {
                for (unsigned j = 0; j < count; j++)
                    s ^= Field::exp(i * degrees[j]);
            }

            synd[i] = s;
            nonZero |= (s != 0);
        }

        return nonZero;
    }

    /**
     * Berlekamp-Massey: the error locator sigma(x) of a set of syndromes.
     *
     * @param synd: the syndromes S_1 to S_2T.
     * @param sigma: the error locator, 2T + 2 coefficients.
     * @return the degree of the locator, the number of errors it places.
     */
    static unsigned locator(const uint8_t *synd, uint8_t *sigma)
    {
        constexpr unsigned SIZE = (2 * T) + 2;
        uint8_t prev[SIZE] = { 1 };
        uint8_t temp[SIZE];
        unsigned L = 0;
        unsigned m = 1;
        uint8_t b = 1;

        sigma[0] = 1;
        for (unsigned i = 1; i < SIZE; i++)
            sigma[i] = 0;

        for (unsigned n = 0; n < (2 * T); n++) {
            uint8_t d = synd[n + 1];
            for (unsigned i = 1; i <= L; i++)
                d ^= Field::mul(sigma[i], synd[n + 1 - i]);

            if (d == 0) {
                m += 1;
                continue;
            }

            const uint8_t coef = Field::mul(d, Field::inv(b));
            for (unsigned i = 0; i < SIZE; i++)
                temp[i] = sigma[i];
            for (unsigned i = 0; (i + m) < SIZE; i++)
                sigma[i + m] ^= Field::mul(coef, prev[i]);

            if ((2 * L) <= n) {
                L = n + 1 - L;
                for (unsigned i = 0; i < SIZE; i++)
                    prev[i] = temp[i];
                b = d;
                m = 1;
            } else {
                m += 1;
            }
        }

        return L;
    }
};

#endif // BCH_H
