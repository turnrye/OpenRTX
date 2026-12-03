/*
 * SPDX-FileCopyrightText: Copyright 2016 Jonathan Naylor G4KLX
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "protocols/P25/ReedSolomon.hpp"

using namespace P25;

const uint8_t ReedSolomon::EXP[64] = {
    1,  2,  4,  8,  16, 32, 3,  6,  12, 24, 48, 35, 5,  10, 20, 40,
    19, 38, 15, 30, 60, 59, 53, 41, 17, 34, 7,  14, 28, 56, 51, 37,
    9,  18, 36, 11, 22, 44, 27, 54, 47, 29, 58, 55, 45, 25, 50, 39,
    13, 26, 52, 43, 21, 42, 23, 46, 31, 62, 63, 61, 57, 49, 33, 0,
};

const uint8_t ReedSolomon::LOG[64] = {
    63, 0,  1,  6,  2,  12, 7,  26, 3,  32, 13, 35, 8,  48, 27, 18,
    4,  24, 33, 16, 14, 52, 36, 54, 9,  45, 49, 38, 28, 41, 19, 56,
    5,  62, 25, 11, 34, 31, 17, 47, 15, 23, 53, 51, 37, 44, 55, 40,
    10, 61, 46, 30, 50, 22, 39, 43, 29, 60, 42, 21, 20, 59, 57, 58,
};

uint8_t ReedSolomon::mul(const uint8_t a, const uint8_t b)
{
    if ((a == 0) || (b == 0))
        return 0;

    return EXP[(LOG[a] + LOG[b]) % FIELD_SIZE];
}

void ReedSolomon::encode(uint8_t *codeword, const size_t n, const size_t k)
{
    const size_t nroots = n - k;

    // Generator polynomial, highest degree first: the product of
    // (x - alpha^i) for i = 1 .. nroots.
    uint8_t gen[MAX_PARITY + 1] = { 1 };
    for (size_t i = 1; i <= nroots; i++) {
        const uint8_t root = EXP[i];
        for (size_t j = i; j > 0; j--)
            gen[j] ^= mul(gen[j - 1], root);
    }

    // Systematic encoding: the parity is the remainder of the division of
    // the data, shifted up by nroots, by the generator.
    uint8_t *parity = codeword + k;
    for (size_t i = 0; i < nroots; i++)
        parity[i] = 0;

    for (size_t i = 0; i < k; i++) {
        const uint8_t feedback = codeword[i] ^ parity[0];
        for (size_t j = 0; j < (nroots - 1); j++)
            parity[j] = parity[j + 1] ^ mul(feedback, gen[j + 1]);
        parity[nroots - 1] = mul(feedback, gen[nroots]);
    }
}

/*
 * Berlekamp-Massey decoder with Chien search and Forney's algorithm, the
 * decoder of the original (24,12,13) class with the code size made a
 * parameter and the error positions mapped onto the shortened codeword.
 * Polynomials are kept in index form, LOG_ZERO standing for 0.
 */
bool ReedSolomon::decode(uint8_t *codeword, const size_t n, const size_t k)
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

    // Syndromes: the codeword evaluated at the roots of the generator
    for (int i = 0; i < nroots; i++)
        S[i] = codeword[0];

    for (size_t j = 1; j < n; j++) {
        for (int i = 0; i < nroots; i++) {
            if (S[i] == 0)
                S[i] = codeword[j];
            else
                S[i] = codeword[j] ^ EXP[(LOG[S[i]] + i + 1) % FIELD_SIZE];
        }
    }

    int synError = 0;
    for (int i = 0; i < nroots; i++) {
        synError |= S[i];
        S[i] = LOG[S[i]];
    }

    if (synError == 0)
        return true;

    lambda[0] = 1;
    for (int i = 1; i <= nroots; i++)
        lambda[i] = 0;

    for (int i = 0; i <= nroots; i++)
        b[i] = LOG[lambda[i]];

    int r = 0;
    int el = 0;
    while (r < nroots) {
        r += 1;

        // Discrepancy at step r, in polynomial form
        int discr = 0;
        for (int i = 0; i < r; i++) {
            if ((lambda[i] != 0) && (S[r - i - 1] != LOG_ZERO))
                discr ^= EXP[(LOG[lambda[i]] + S[r - i - 1]) % FIELD_SIZE];
        }

        discr = LOG[discr];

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
                t[i + 1] = lambda[i + 1] ^ EXP[(discr + b[i]) % FIELD_SIZE];
            else
                t[i + 1] = lambda[i + 1];
        }

        if ((2 * el) <= (r - 1)) {
            el = r - el;
            // b(x) = lambda(x) / discr
            for (int i = 0; i <= nroots; i++) {
                if (lambda[i] != 0)
                    b[i] = (LOG[lambda[i]] - discr + FIELD_SIZE) % FIELD_SIZE;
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

    int degLambda = 0;
    for (int i = 0; i <= nroots; i++) {
        lambda[i] = LOG[lambda[i]];
        if (lambda[i] != LOG_ZERO)
            degLambda = i;
    }

    // Chien search for the roots of the error locator
    for (int i = 1; i <= nroots; i++)
        reg[i] = lambda[i];

    int count = 0;
    for (int i = 1; i <= static_cast<int>(FIELD_SIZE); i++) {
        int q = 1;
        for (int j = degLambda; j >= 1; j--) {
            if (reg[j] != LOG_ZERO) {
                reg[j] = (reg[j] + j) % FIELD_SIZE;
                q ^= EXP[reg[j]];
            }
        }

        if (q == 0) {
            // A root alpha^i is the inverse of the locator alpha^(63 - i):
            // an error on the term of degree 63 - i.
            root[count] = i;
            locn[count] = static_cast<int>(FIELD_SIZE) - i;
            count += 1;
            if (count == degLambda)
                break;
        }
    }

    // As many roots as the locator's degree, all of them inside the
    // shortened codeword, or the codeword is beyond repair.
    if (degLambda != count)
        return false;

    for (int i = 0; i < count; i++) {
        if (locn[i] >= static_cast<int>(n))
            return false;
    }

    // Error evaluator omega(x) = S(x) * lambda(x) mod x^nroots
    int degOmega = 0;
    for (int i = 0; i < nroots; i++) {
        int tmp = 0;
        for (int j = (degLambda < i) ? degLambda : i; j >= 0; j--) {
            if ((S[i - j] != LOG_ZERO) && (lambda[j] != LOG_ZERO))
                tmp ^= EXP[(S[i - j] + lambda[j]) % FIELD_SIZE];
        }

        if (tmp != 0)
            degOmega = i;

        omega[i] = LOG[tmp];
    }

    omega[nroots] = LOG_ZERO;

    // Error values: omega(1 / X) over the derivative of lambda at 1 / X
    for (int j = count - 1; j >= 0; j--) {
        int num = 0;
        for (int i = degOmega; i >= 0; i--) {
            if (omega[i] != LOG_ZERO)
                num ^= EXP[(omega[i] + i * root[j]) % FIELD_SIZE];
        }

        int den = 0;
        int i = (degLambda < nroots) ? degLambda : nroots;
        for (i &= ~1; i >= 0; i -= 2) {
            if (lambda[i + 1] != LOG_ZERO)
                den ^= EXP[(lambda[i + 1] + i * root[j]) % FIELD_SIZE];
        }

        if (den == 0)
            return false;

        // The first symbol is the term of the highest degree, n - 1
        if (num != 0) {
            const size_t pos = n - 1 - static_cast<size_t>(locn[j]);
            codeword[pos] ^=
                EXP[(LOG[num] + FIELD_SIZE - LOG[den]) % FIELD_SIZE];
        }
    }

    return true;
}

void ReedSolomon::toHexBits(const uint8_t *bits, uint8_t *hex,
                            const size_t count)
{
    for (size_t i = 0; i < count; i++) {
        uint8_t value = 0;
        for (size_t j = 0; j < 6; j++) {
            const size_t pos = (6 * i) + j;
            const uint8_t bit = (bits[pos / 8] >> (7 - (pos % 8))) & 1;
            value = static_cast<uint8_t>((value << 1) | bit);
        }
        hex[i] = value;
    }
}

void ReedSolomon::fromHexBits(const uint8_t *hex, uint8_t *bits,
                              const size_t count)
{
    for (size_t i = 0; i < count; i++) {
        for (size_t j = 0; j < 6; j++) {
            const size_t pos = (6 * i) + j;
            const uint8_t mask = static_cast<uint8_t>(0x80 >> (pos % 8));
            if ((hex[i] >> (5 - j)) & 1)
                bits[pos / 8] |= mask;
            else
                bits[pos / 8] &= static_cast<uint8_t>(~mask);
        }
    }
}
