/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <random>

#include "core/trellis.hpp"

// The rate 1/2 transitions of P25 (TIA-102.BAAA-B 6.2)
static constexpr uint8_t TRANSITIONS[4][4] = {
    { 0x2, 0xC, 0x1, 0xF },
    { 0xE, 0x0, 0xD, 0x3 },
    { 0x9, 0x7, 0xA, 0x4 },
    { 0x5, 0xB, 0x6, 0x8 },
};

static const TrellisCode<4> CODE(TRANSITIONS);
using Code = TrellisCode<4>;

TEST_CASE("Trellis interleaver is a permutation", "[trellis]")
{
    bool seen[Code::DIBITS] = {};
    for (size_t k = 0; k < Code::DIBITS; k++) {
        const size_t pos = Code::deinterleave(k);
        REQUIRE(pos < Code::DIBITS);
        REQUIRE(seen[pos] == false);
        seen[pos] = true;
    }
}

TEST_CASE("Trellis blocks decode back at no cost", "[trellis]")
{
    std::mt19937_64 rng(1);
    for (unsigned i = 0; i < 1000; i++) {
        uint8_t in[Code::SYMBOLS];
        for (auto &s : in)
            s = rng() % 4;

        uint8_t dibits[Code::DIBITS];
        uint8_t out[Code::SYMBOLS];
        CODE.encode(in, dibits);
        REQUIRE(CODE.decode(dibits, nullptr, out) == 0);
        for (size_t s = 0; s < Code::SYMBOLS; s++)
            REQUIRE(out[s] == in[s]);
    }
}

TEST_CASE("Trellis corrects a bit error anywhere", "[trellis]")
{
    std::mt19937_64 rng(2);
    for (unsigned i = 0; i < (2 * Code::DIBITS); i++) {
        uint8_t in[Code::SYMBOLS];
        for (auto &s : in)
            s = rng() % 4;

        uint8_t dibits[Code::DIBITS];
        CODE.encode(in, dibits);
        dibits[i / 2] ^= 1 << (i % 2);

        uint8_t out[Code::SYMBOLS];
        REQUIRE(CODE.decode(dibits, nullptr, out) == Code::SOFT_MAX);
        for (size_t s = 0; s < Code::SYMBOLS; s++)
            REQUIRE(out[s] == in[s]);
    }
}
