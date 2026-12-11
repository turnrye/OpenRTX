/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

#include "core/conv_encoder.hpp"
#include "core/viterbi.hpp"

/* Input bits of the round trip blocks, two tail bits included. */
static constexpr size_t STEPS = 330;

/* Tail bits of a K = 3 code. */
static constexpr size_t TAIL = 2;

/* Coded bits of a block. */
static constexpr size_t CODED = 2 * STEPS;

using Encoder = ConvEncoder<3, 07, 05>;
using Decoder = Viterbi<3, 07, 05, STEPS>;

/**
 * A linear congruential generator, so the blocks are the same everywhere.
 */
static uint32_t nextRandom(uint32_t &seed)
{
    seed = (seed * 1103515245u) + 12345u;
    return seed >> 16;
}

/**
 * Make a block of random bits ending with the zero tail and encode it.
 *
 * @param seed: random seed.
 * @param bits: input bits.
 * @param coded: coded bits, as soft bits at full confidence.
 */
static void makeBlock(uint32_t seed, std::array<uint8_t, STEPS> &bits,
                      std::array<uint8_t, CODED> &coded)
{
    Encoder enc;

    for (size_t t = 0; t < STEPS; t++) {
        bits[t] = (t < (STEPS - TAIL)) ? (nextRandom(seed) & 1u) : 0u;
        const uint8_t pair = enc.encode(bits[t]);
        coded[2 * t] = (pair & 1u) ? Decoder::SOFT_ONE : 0;
        coded[(2 * t) + 1] = (pair & 2u) ? Decoder::SOFT_ONE : 0;
    }
}

/**
 * Decode a block and count the input bits it got wrong.
 *
 * @param coded: coded soft bits.
 * @param bits: input bits sent.
 * @param distance: distance the decoder reports.
 * @return the number of wrong bits.
 */
static size_t decodeErrors(const std::array<uint8_t, CODED> &coded,
                           const std::array<uint8_t, STEPS> &bits,
                           uint32_t &distance)
{
    Decoder dec;
    size_t errors = 0;

    distance = dec.decode([&coded](size_t i) { return coded[i]; }, STEPS, true,
                          [&bits, &errors](size_t t, uint8_t bit) {
                              if (bit != bits[t])
                                  errors++;
                          });
    return errors;
}

TEST_CASE("Convolutional encoder gives the textbook K=3 (7,5) sequence",
          "[viterbi]")
{
    static constexpr std::array<uint8_t, 6> IN = { 1, 0, 1, 1, 0, 0 };
    static constexpr std::array<uint8_t, 6> OUT = {
        0x3, 0x1, 0x0, 0x2, 0x2, 0x3,
    };
    Encoder enc;

    for (size_t i = 0; i < IN.size(); i++)
        REQUIRE(enc.encode(IN[i]) == OUT[i]);
}

TEST_CASE("Viterbi decodes an error-free block exactly", "[viterbi]")
{
    std::array<uint8_t, STEPS> bits;
    std::array<uint8_t, CODED> coded;
    uint32_t distance;

    for (uint32_t seed = 1; seed < 20; seed++) {
        makeBlock(seed, bits, coded);
        REQUIRE(decodeErrors(coded, bits, distance) == 0);
        REQUIRE(distance == 0);
    }
}

TEST_CASE("Viterbi corrects spread hard bit errors and counts them",
          "[viterbi]")
{
    std::array<uint8_t, STEPS> bits;
    std::array<uint8_t, CODED> coded;
    uint32_t distance;

    makeBlock(7, bits, coded);

    /* One error every 20 coded bits is within the free distance (5). */
    size_t flipped = 0;
    for (size_t i = 3; i < CODED; i += 20) {
        coded[i] ^= Decoder::SOFT_ONE;
        flipped++;
    }

    REQUIRE(decodeErrors(coded, bits, distance) == 0);
    REQUIRE(distance == (flipped * Decoder::SOFT_ONE));
}

TEST_CASE("Viterbi uses soft bits that are wrong but unsure", "[viterbi]")
{
    std::array<uint8_t, STEPS> bits;
    std::array<uint8_t, CODED> coded;
    uint32_t distance;

    makeBlock(11, bits, coded);

    /* Two adjacent coded bits wrong every 8, beyond what hard decisions
     * correct, but each only slightly past the threshold. */
    for (size_t i = 0; i < CODED; i += 8) {
        coded[i] = (coded[i] != 0) ? 120 : 135;
        coded[i + 1] = (coded[i + 1] != 0) ? 120 : 135;
    }

    REQUIRE(decodeErrors(coded, bits, distance) == 0);
}

TEST_CASE("Viterbi works with other constraint lengths", "[viterbi]")
{
    /* The M17 code: K = 5, generators 0x19 and 0x17. */
    static constexpr size_t STEPS5 = 100;
    ConvEncoder<5, 0x19, 0x17> enc;
    Viterbi<5, 0x19, 0x17, STEPS5> dec;
    std::array<uint8_t, STEPS5> bits;
    std::array<uint8_t, 2 * STEPS5> coded;
    uint32_t seed = 3;

    for (size_t t = 0; t < STEPS5; t++) {
        bits[t] = (t < (STEPS5 - 4)) ? (nextRandom(seed) & 1u) : 0u;
        const uint8_t pair = enc.encode(bits[t]);
        coded[2 * t] = (pair & 1u) ? 255 : 0;
        coded[(2 * t) + 1] = (pair & 2u) ? 255 : 0;
    }

    coded[10] ^= 255;
    coded[90] ^= 255;

    size_t errors = 0;
    dec.decode([&coded](size_t i) { return coded[i]; }, STEPS5, true,
               [&bits, &errors](size_t t, uint8_t bit) {
                   if (bit != bits[t])
                       errors++;
               });
    REQUIRE(errors == 0);
}
