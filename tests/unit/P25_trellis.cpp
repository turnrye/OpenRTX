/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#include "protocols/P25/modem/Trellis.hpp"

using namespace P25;

static void fill(uint32_t &rng, uint8_t *data, const size_t len)
{
    for (size_t i = 0; i < len; i++) {
        rng = 0x41C64E6D * rng + 0x3039;
        data[i] = static_cast<uint8_t>(rng >> 16);
    }
}

static void flipBit(uint8_t *data, const size_t bit)
{
    data[bit / 8] ^= 0x80 >> (bit % 8);
}

TEST_CASE("P25 rate 1/2 trellis encode/decode without errors", "[p25][trellis]")
{
    uint32_t rng = 0x12345678;

    for (int n = 0; n < 100; n++) {
        uint8_t data[Trellis::DATA_BYTES];
        uint8_t coded[Trellis::BLOCK_BYTES];
        uint8_t decoded[Trellis::DATA_BYTES];
        fill(rng, data, sizeof(data));

        Trellis::encode(data, coded);
        Trellis::decode(coded, decoded);
        REQUIRE(memcmp(data, decoded, sizeof(data)) == 0);
    }
}

TEST_CASE("P25 rate 1/2 trellis corrects scattered bit errors",
          "[p25][trellis]")
{
    // Errors far apart, one every 40 bits: each is alone in the decoder's
    // memory and is always corrected.
    static constexpr size_t SPACING = 40;
    uint32_t rng = 0x9ABCDEF0;

    for (int n = 0; n < 100; n++) {
        uint8_t data[Trellis::DATA_BYTES];
        uint8_t coded[Trellis::BLOCK_BYTES];
        uint8_t decoded[Trellis::DATA_BYTES];
        fill(rng, data, sizeof(data));
        Trellis::encode(data, coded);

        const size_t offset = n % SPACING;
        for (size_t bit = offset; bit < Trellis::BLOCK_BITS; bit += SPACING)
            flipBit(coded, bit);

        Trellis::decode(coded, decoded);
        REQUIRE(memcmp(data, decoded, sizeof(data)) == 0);
    }
}

TEST_CASE("P25 rate 1/2 trellis soft decoding discounts unreliable bits",
          "[p25][trellis]")
{
    // One error every 5 bits is past the reach of the hard decoder; flagged
    // as barely reliable, the soft decoder corrects them all.
    static constexpr size_t SPACING = 5;
    static constexpr uint8_t MARGINAL = Trellis::SOFT_NONE + 8;
    uint32_t rng = 0x0BADCAFE;
    size_t hardFailures = 0;

    for (int n = 0; n < 100; n++) {
        uint8_t data[Trellis::DATA_BYTES];
        uint8_t coded[Trellis::BLOCK_BYTES];
        uint8_t soft[Trellis::BLOCK_BITS];
        uint8_t decoded[Trellis::DATA_BYTES];
        fill(rng, data, sizeof(data));
        Trellis::encode(data, coded);
        memset(soft, Trellis::SOFT_MAX, sizeof(soft));

        const size_t offset = n % SPACING;
        for (size_t bit = offset; bit < Trellis::BLOCK_BITS; bit += SPACING) {
            flipBit(coded, bit);
            soft[bit] = MARGINAL;
        }

        Trellis::decode(coded, decoded);
        hardFailures += (memcmp(data, decoded, sizeof(data)) != 0) ? 1 : 0;

        Trellis::decode(coded, soft, decoded);
        REQUIRE(memcmp(data, decoded, sizeof(data)) == 0);
    }

    CHECK(hardFailures > 0);
}
