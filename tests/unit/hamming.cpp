/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>

#include "core/hamming.h"

// The P25 (15,11,3) code and the DMR (16,11,4) embedded link control code
static constexpr uint8_t SYNDROMES_15_11[] = {
    0xF, 0x7, 0xB, 0x3, 0xD, 0x5, 0x9, 0xE, 0x6, 0xA, 0xC, 0x1, 0x2, 0x4, 0x8,
};

static constexpr uint8_t SYNDROMES_16_11[] = {
    0x19, 0x0B, 0x1F, 0x07, 0x0E, 0x15, 0x1A, 0x0D,
    0x13, 0x16, 0x1C, 0x01, 0x02, 0x04, 0x08, 0x10,
};

static const struct hammingCode CODE_15_11 = {
    SYNDROMES_15_11,
    15,
    11,
};

static const struct hammingCode CODE_16_11 = {
    SYNDROMES_16_11,
    16,
    11,
};

TEST_CASE("Hamming codewords pass and keep their data", "[hamming]")
{
    for (uint32_t data = 0; data < (1U << 11); data++) {
        uint32_t word = hamming_encode(&CODE_15_11, data);
        REQUIRE((word >> 4) == data);
        REQUIRE(hamming_decode(&CODE_15_11, &word, 0) == 0);

        word = hamming_encode(&CODE_16_11, data);
        REQUIRE((word >> 5) == data);
        REQUIRE(hamming_decode(&CODE_16_11, &word, 0) == 0);
    }
}

TEST_CASE("Hamming corrects any single error", "[hamming]")
{
    for (uint32_t data = 0; data < (1U << 11); data += 7) {
        const uint32_t word = hamming_encode(&CODE_15_11, data);

        for (size_t pos = 0; pos < 15; pos++) {
            uint32_t rx = word ^ (1U << pos);
            REQUIRE(hamming_decode(&CODE_15_11, &rx, 0) == 1);
            REQUIRE(rx == word);
        }
    }
}

TEST_CASE("Extended Hamming detects double errors", "[hamming]")
{
    const uint32_t word = hamming_encode(&CODE_16_11, 0x5A5);

    for (size_t a = 0; a < 16; a++) {
        for (size_t b = a + 1; b < 16; b++) {
            const uint32_t sent = word ^ (1U << a) ^ (1U << b);
            uint32_t rx = sent;
            REQUIRE(hamming_decode(&CODE_16_11, &rx, 0) == -EBADMSG);
            REQUIRE(rx == sent);
        }
    }
}

TEST_CASE("Hamming corrects two errors on erased positions", "[hamming]")
{
    const uint32_t word = hamming_encode(&CODE_15_11, 0x3C3);

    for (size_t a = 0; a < 15; a++) {
        for (size_t b = a + 1; b < 15; b++) {
            const uint32_t erased = (1U << a) | (1U << b);
            uint32_t rx = word ^ erased;
            REQUIRE(hamming_decode(&CODE_15_11, &rx, erased) == 1);
            REQUIRE(rx == word);
        }
    }
}
