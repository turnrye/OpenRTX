/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <random>

#include "core/galois.hpp"
#include "core/reed_solomon.hpp"

// Codes over GF(2^6), x^6 + x + 1, and over GF(2^8), x^8 + x^4 + x^3 + x^2 + 1
using Field6 = GaloisField<6, 0x43>;
using Field8 = GaloisField<8, 0x11D>;
using Code6 = ReedSolomon<Field6, 16>;
using Code8 = ReedSolomon<Field8, 16>;

/**
 * Encode random data, put symbol errors on distinct positions and decode.
 *
 * @return the decoder's return value. Within the reach of the code the
 * decoded word is checked against the one sent; past it, a word the decoder
 * returns must be a code word.
 */
template <class Code, unsigned ORDER>
static int roundTrip(std::mt19937_64 &rng, const size_t n, const size_t k,
                     const unsigned errors)
{
    uint8_t sent[ORDER];
    uint8_t word[ORDER];
    for (size_t i = 0; i < k; i++)
        sent[i] = rng() % (ORDER + 1);

    Code::encode(sent, n, k);
    memcpy(word, sent, n);

    bool hit[ORDER] = {};
    for (unsigned e = 0; e < errors;) {
        const size_t pos = rng() % n;
        if (hit[pos])
            continue;

        hit[pos] = true;
        word[pos] ^= 1 + (rng() % ORDER);
        e++;
    }

    const int ret = Code::decode(word, n, k);
    if ((ret >= 0) && ((2 * errors) <= (n - k)))
        REQUIRE(memcmp(word, sent, n) == 0);
    else if (ret >= 0)
        REQUIRE(Code::decode(word, n, k) == 0);

    return ret;
}

TEST_CASE("GF(2^8) tables are a field", "[rs][galois]")
{
    for (unsigned a = 1; a <= Field8::ORDER; a++) {
        REQUIRE(Field8::exp(Field8::log(a)) == a);
        REQUIRE(Field8::mul(a, Field8::inv(a)) == 1);
    }

    REQUIRE(Field8::log(0) == Field8::LOG_ZERO);
}

TEST_CASE("Reed-Solomon code words are systematic and pass", "[rs]")
{
    std::mt19937_64 rng(1);
    uint8_t data[12];
    uint8_t word[12];
    for (unsigned i = 0; i < 1000; i++) {
        for (size_t j = 0; j < 9; j++)
            data[j] = rng();

        memcpy(word, data, 9);
        Code8::encode(word, 12, 9);
        REQUIRE(memcmp(word, data, 9) == 0);
        REQUIRE(Code8::decode(word, 12, 9) == 0);
    }
}

TEST_CASE("Reed-Solomon generator has the roots alpha^1 to alpha^3", "[rs]")
{
    // x^3 + 14x^2 + 56x + 64 over GF(2^8): the parity of a lone 1 in the
    // last data symbol is the generator's remainder, the coefficients
    uint8_t word[12] = {};
    word[8] = 1;
    Code8::encode(word, 12, 9);
    REQUIRE(word[9] == 14);
    REQUIRE(word[10] == 56);
    REQUIRE(word[11] == 64);
}

TEST_CASE("Reed-Solomon corrects up to (n - k) / 2 errors", "[rs]")
{
    std::mt19937_64 rng(2);
    const size_t codes[][2] = { { 24, 12 }, { 24, 16 }, { 36, 20 } };
    for (const auto &code : codes) {
        const unsigned t = (code[0] - code[1]) / 2;
        for (unsigned errors = 0; errors <= t; errors++) {
            for (unsigned i = 0; i < 500; i++) {
                const int ret = roundTrip<Code6, 63>(rng, code[0], code[1],
                                                     errors);
                REQUIRE(ret == static_cast<int>(errors));
            }
        }
    }

    for (unsigned errors = 0; errors <= 8; errors++) {
        for (unsigned i = 0; i < 500; i++) {
            const int ret = roundTrip<Code8, 255>(rng, 64, 48, errors);
            REQUIRE(ret == static_cast<int>(errors));
        }
    }
}

TEST_CASE("Reed-Solomon fails cleanly past its reach", "[rs]")
{
    // Thirteen errors, the code distance, on the (24,12,13) code: a decoder
    // that reports success there is wrong but for a rare miscorrection.
    std::mt19937_64 rng(3);
    unsigned failures = 0;
    for (unsigned i = 0; i < 2000; i++) {
        const int ret = roundTrip<Code6, 63>(rng, 24, 12, 13);
        if (ret < 0) {
            REQUIRE(ret == -EBADMSG);
            failures++;
        }
    }

    REQUIRE(failures > 1900);
}
