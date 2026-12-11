/*
 * SPDX-FileCopyrightText: Copyright 2016 Jonathan Naylor G4KLX
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef REED_SOLOMON_H
#define REED_SOLOMON_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cerrno>
#include <cstddef>
#include <cstdint>

/**
 * Reed-Solomon codes over a Galois field, shortened from the full length
 * Field::ORDER to any length n with k data symbols. The generator
 * polynomial has the roots alpha^1 to alpha^(n - k). A code word holds one
 * symbol per byte, the k data symbols first, then the n - k parity symbols;
 * the first symbol is the term of the highest degree.
 *
 * @tparam Field: the GaloisField of the symbols.
 * @tparam MAX_PARITY: most parity symbols, n - k, of a code used.
 */
template <class Field, size_t MAX_PARITY>
class ReedSolomon
{
public:
    /**
     * Compute the parity of a code word.
     *
     * @param codeword: n symbols, the k data symbols first; the n - k
     * parity symbols after them are written.
     * @param n: code word length, at most Field::ORDER.
     * @param k: data length; n - k is at most MAX_PARITY.
     */
    static void encode(uint8_t *codeword, const size_t n, const size_t k)
    {
        const size_t nroots = n - k;

        // Generator polynomial, highest degree first: the product of
        // (x - alpha^i) for i = 1 .. nroots.
        uint8_t gen[MAX_PARITY + 1] = { 1 };
        for (size_t i = 1; i <= nroots; i++) {
            const uint8_t root = Field::exp(i);
            for (size_t j = i; j > 0; j--)
                gen[j] ^= Field::mul(gen[j - 1], root);
        }

        // Systematic encoding: the parity is the remainder of the division
        // of the data, shifted up by nroots, by the generator.
        uint8_t *parity = codeword + k;
        for (size_t i = 0; i < nroots; i++)
            parity[i] = 0;

        for (size_t i = 0; i < k; i++) {
            const uint8_t feedback = codeword[i] ^ parity[0];
            for (size_t j = 0; j < (nroots - 1); j++)
                parity[j] = parity[j + 1] ^ Field::mul(feedback, gen[j + 1]);
            parity[nroots - 1] = Field::mul(feedback, gen[nroots]);
        }
    }

    /**
     * Correct a code word in place, up to (n - k) / 2 symbol errors.
     *
     * @param codeword: n symbols, data first.
     * @param n: code word length, at most Field::ORDER.
     * @param k: data length; n - k is at most MAX_PARITY.
     * @return the number of symbols corrected, or -EBADMSG if the code word
     * is past the reach of the code.
     */
    static int decode(uint8_t *codeword, const size_t n, const size_t k);

private:
    static constexpr int ORDER = Field::ORDER;       ///< Non-zero elements.
    static constexpr int LOG_ZERO = Field::LOG_ZERO; ///< Index form of zero.
};

/*
 * Berlekamp-Massey decoder with Chien search and Forney's algorithm, with
 * the error positions mapped onto the shortened code word. Polynomials are
 * kept in index form, LOG_ZERO standing for 0.
 */
template <class Field, size_t MAX_PARITY>
int ReedSolomon<Field, MAX_PARITY>::decode(uint8_t *codeword, const size_t n,
                                           const size_t k)
{
    const int nroots = static_cast<int>(n - k);
    int lambda[MAX_PARITY + 2]; // error locator
    int S[MAX_PARITY + 1];      // syndromes
    int b[MAX_PARITY + 2];
    int t[MAX_PARITY + 2];
    int omega[MAX_PARITY + 2];
    int root[MAX_PARITY + 1];
    int reg[MAX_PARITY + 2];
    int locn[MAX_PARITY + 1];

    // Syndromes: the code word evaluated at the roots of the generator
    for (int i = 0; i < nroots; i++)
        S[i] = codeword[0];

    for (size_t j = 1; j < n; j++) {
        for (int i = 0; i < nroots; i++) {
            if (S[i] == 0)
                S[i] = codeword[j];
            else
                S[i] = codeword[j] ^ Field::exp(Field::log(S[i]) + i + 1);
        }
    }

    int synError = 0;
    for (int i = 0; i < nroots; i++) {
        synError |= S[i];
        S[i] = Field::log(S[i]);
    }

    if (synError == 0)
        return 0;

    lambda[0] = 1;
    for (int i = 1; i <= nroots; i++)
        lambda[i] = 0;

    for (int i = 0; i <= nroots; i++)
        b[i] = Field::log(lambda[i]);

    int r = 0;
    int el = 0;
    while (r < nroots) {
        r += 1;

        // Discrepancy at step r, in polynomial form
        int discr = 0;
        for (int i = 0; i < r; i++) {
            if ((lambda[i] != 0) && (S[r - i - 1] != LOG_ZERO))
                discr ^= Field::exp(Field::log(lambda[i]) + S[r - i - 1]);
        }

        discr = Field::log(discr);

        if (discr == LOG_ZERO) {
            for (int i = nroots; i >= 1; i--)
                b[i] = b[i - 1];
            b[0] = LOG_ZERO;
            continue;
        }

        // t(x) = lambda(x) - discr * x * b(x)
        t[0] = lambda[0];
        for (int i = 0; i < nroots; i++) {
            if (b[i] != LOG_ZERO)
                t[i + 1] = lambda[i + 1] ^ Field::exp(discr + b[i]);
            else
                t[i + 1] = lambda[i + 1];
        }

        if ((2 * el) <= (r - 1)) {
            el = r - el;
            // b(x) = lambda(x) / discr
            for (int i = 0; i <= nroots; i++) {
                if (lambda[i] != 0)
                    b[i] = (Field::log(lambda[i]) - discr + ORDER) % ORDER;
                else
                    b[i] = LOG_ZERO;
            }
        } else {
            for (int i = nroots; i >= 1; i--)
                b[i] = b[i - 1];
            b[0] = LOG_ZERO;
        }

        for (int i = 0; i <= nroots; i++)
            lambda[i] = t[i];
    }

    // The term past the last, read by the derivative of an even degree
    // locator, is zero.
    int degLambda = 0;
    for (int i = 0; i <= nroots; i++) {
        lambda[i] = Field::log(lambda[i]);
        if (lambda[i] != LOG_ZERO)
            degLambda = i;
    }

    lambda[nroots + 1] = LOG_ZERO;

    // Chien search for the roots of the error locator
    for (int i = 1; i <= nroots; i++)
        reg[i] = lambda[i];

    int count = 0;
    for (int i = 1; i <= ORDER; i++) {
        int q = 1;
        for (int j = degLambda; j >= 1; j--) {
            if (reg[j] != LOG_ZERO) {
                reg[j] = (reg[j] + j) % ORDER;
                q ^= Field::exp(reg[j]);
            }
        }

        if (q == 0) {
            // A root alpha^i is the inverse of the locator alpha^(ORDER - i):
            // an error on the term of degree ORDER - i.
            root[count] = i;
            locn[count] = ORDER - i;
            count += 1;
            if (count == degLambda)
                break;
        }
    }

    // As many roots as the locator's degree, all of them inside the
    // shortened code word, or the code word is beyond repair.
    if (degLambda != count)
        return -EBADMSG;

    for (int i = 0; i < count; i++) {
        if (locn[i] >= static_cast<int>(n))
            return -EBADMSG;
    }

    // Error evaluator omega(x) = S(x) * lambda(x) mod x^nroots
    int degOmega = 0;
    for (int i = 0; i < nroots; i++) {
        int tmp = 0;
        for (int j = (degLambda < i) ? degLambda : i; j >= 0; j--) {
            if ((S[i - j] != LOG_ZERO) && (lambda[j] != LOG_ZERO))
                tmp ^= Field::exp(S[i - j] + lambda[j]);
        }

        if (tmp != 0)
            degOmega = i;

        omega[i] = Field::log(tmp);
    }

    omega[nroots] = LOG_ZERO;

    // Error values: omega(1 / X) over the derivative of lambda at 1 / X
    for (int j = count - 1; j >= 0; j--) {
        int num = 0;
        for (int i = degOmega; i >= 0; i--) {
            if (omega[i] != LOG_ZERO)
                num ^= Field::exp(omega[i] + (i * root[j]));
        }

        int den = 0;
        int i = (degLambda < nroots) ? degLambda : nroots;
        for (i &= ~1; i >= 0; i -= 2) {
            if (lambda[i + 1] != LOG_ZERO)
                den ^= Field::exp(lambda[i + 1] + (i * root[j]));
        }

        if (den == 0)
            return -EBADMSG;

        // The first symbol is the term of the highest degree, n - 1
        if (num != 0) {
            const size_t pos = n - 1 - static_cast<size_t>(locn[j]);
            codeword[pos] ^=
                Field::exp(Field::log(num) + ORDER - Field::log(den));
        }
    }

    return count;
}

#endif // REED_SOLOMON_H
