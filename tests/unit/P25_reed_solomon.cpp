/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#include "protocols/P25/ReedSolomon.hpp"

using namespace P25;

/*
 * Parity of the (24,12,13) codeword whose data is a single 1 in the first
 * hex bit: the first row of the generator matrix the RS(24,12,13) class
 * carried before it used the generic codec.
 */
static constexpr uint8_t RS241213_ROW0[12] = {
    062, 044, 003, 025, 014, 016, 027, 003, 053, 004, 036, 047,
};

/*
 * A clear encryption sync, MI 0, ALGID $80, KID 0, with its (24,16,9)
 * parity: MMDVMHost's DUMMY_LDU2 constant (P25Data.cpp, GPL-2.0-or-later).
 */
static constexpr uint8_t CLEAR_ESS[18] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x80, 0x00, 0x00, 0xAC, 0xB8, 0xA4, 0x9B, 0xDC, 0x75,
};

static uint32_t rng = 0x12345678;

static uint8_t nextHex()
{
    rng = (rng * 1103515245u) + 12345u;
    return static_cast<uint8_t>((rng >> 16) & 0x3F);
}

/*
 * Encode random data, hit `errors` distinct symbols with random non-zero
 * values and check the decoder restores the codeword.
 */
static void roundTrip(const size_t n, const size_t k, const size_t errors)
{
    for (int trial = 0; trial < 200; trial++) {
        uint8_t code[36];
        for (size_t i = 0; i < k; i++)
            code[i] = nextHex();
        ReedSolomon::encode(code, n, k);

        uint8_t rx[36];
        memcpy(rx, code, n);
        bool hit[36] = {};
        for (size_t e = 0; e < errors; e++) {
            size_t pos;
            do {
                pos = nextHex() % n;
            } while (hit[pos]);
            hit[pos] = true;

            uint8_t flip;
            do {
                flip = nextHex();
            } while (flip == 0);
            rx[pos] ^= flip;
        }

        REQUIRE(ReedSolomon::decode(rx, n, k));
        REQUIRE(memcmp(rx, code, n) == 0);
    }
}

TEST_CASE("P25 RS encoder matches the reference parities", "[p25][rs]")
{
    uint8_t code[24] = { 1 };
    ReedSolomon::encode(code, 24, 12);
    CHECK(memcmp(code + 12, RS241213_ROW0, 12) == 0);

    uint8_t hex[24];
    ReedSolomon::toHexBits(CLEAR_ESS, hex, 24);
    uint8_t parity[8];
    memcpy(parity, hex + 16, 8);
    ReedSolomon::encode(hex, 24, 16);
    CHECK(memcmp(hex + 16, parity, 8) == 0);

    uint8_t bytes[18] = {};
    ReedSolomon::fromHexBits(hex, bytes, 24);
    CHECK(memcmp(bytes, CLEAR_ESS, 18) == 0);
}

TEST_CASE("P25 RS decoders correct up to their capacity", "[p25][rs]")
{
    SECTION("(24,12,13), six errors")
    {
        for (size_t e = 0; e <= 6; e++)
            roundTrip(24, 12, e);
    }
    SECTION("(24,16,9), four errors")
    {
        for (size_t e = 0; e <= 4; e++)
            roundTrip(24, 16, e);
    }
    SECTION("(36,20,17), eight errors")
    {
        for (size_t e = 0; e <= 8; e++)
            roundTrip(36, 20, e);
    }
}

TEST_CASE("P25 RS decoder flags most words beyond its capacity", "[p25][rs]")
{
    size_t rejected = 0;
    for (int trial = 0; trial < 200; trial++) {
        uint8_t code[24];
        for (size_t i = 0; i < 12; i++)
            code[i] = nextHex();
        ReedSolomon::encode(code, 24, 12);

        // Ten symbol errors: four more than the code corrects
        for (size_t pos = 0; pos < 20; pos += 2)
            code[pos] ^= 0x15;

        uint8_t data[12];
        memcpy(data, code, 12);
        if (ReedSolomon::decode(code, 24, 12) == false)
            rejected += 1;
    }

    CHECK(rejected > 150);
}
