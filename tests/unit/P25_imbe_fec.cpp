/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>

#include "protocols/P25/AMBEFEC.h"
#include "protocols/P25/P25Audio.h"
#include "protocols/P25/P25Utils.h"

static constexpr size_t LDU_BYTES = 216;
static constexpr size_t FRAME_BYTES = 11;
static constexpr size_t FRAME_BITS = 88;
static constexpr size_t U7_START = 81; ///< u0-u3 12 bits, u4-u6 11 bits.
static constexpr size_t CODED_BITS = 144;
static constexpr size_t CODED_BYTES = CODED_BITS / 8;

// The first IMBE field of an LDU, status symbols included (TIA-102.BAAA-B,
// LDU layout), as CP25Audio places it.
static constexpr unsigned int FIELD_START = 114;
static constexpr unsigned int FIELD_STOP = 262;

static uint32_t lcg(uint32_t &s)
{
    s = 0x41C64E6D * s + 0x3039;
    return s >> 16;
}

static void randomFrame(uint32_t &seed, uint8_t *frame)
{
    for (size_t i = 0; i < FRAME_BYTES; i++)
        frame[i] = static_cast<uint8_t>(lcg(seed));
}

/*
 * Encode an IMBE frame as the first field of an LDU, and return that field
 * as it would arrive over the air: 144 interleaved, whitened coded bits.
 */
static void codedField(const uint8_t *frame, uint8_t *coded)
{
    CP25Audio audio;
    uint8_t ldu[LDU_BYTES] = {};

    audio.encode(ldu, frame, 0);
    CP25Utils::decode(ldu, coded, FIELD_START, FIELD_STOP);
}

/*
 * Run the receive FEC on a coded field and return the IMBE frame it
 * decodes to.
 */
static void decodeField(const uint8_t *coded, uint8_t *frame)
{
    CP25Audio audio;
    uint8_t ldu[LDU_BYTES] = {};

    CP25Utils::encode(coded, ldu, FIELD_START, FIELD_STOP);
    audio.process(ldu);
    audio.decode(ldu, frame, 0);
}

static void flipBit(uint8_t *bytes, size_t bit)
{
    bytes[bit / 8] ^= 0x80 >> (bit % 8);
}

/*
 * Bits of two frames that differ, counted separately in the FEC-protected
 * u0 to u6 and in the uncoded u7.
 */
static void frameDiff(const uint8_t *a, const uint8_t *b, size_t &coded,
                      size_t &uncoded)
{
    coded = 0;
    uncoded = 0;
    for (size_t bit = 0; bit < FRAME_BITS; bit++) {
        const uint8_t mask = 0x80 >> (bit % 8);
        if (((a[bit / 8] ^ b[bit / 8]) & mask) == 0)
            continue;
        if (bit < U7_START)
            coded++;
        else
            uncoded++;
    }
}

TEST_CASE("P25 IMBE FEC corrects any single bit error", "[p25][imbe][fec]")
{
    uint32_t seed = 0x1D25;

    for (int trial = 0; trial < 64; trial++) {
        uint8_t frame[FRAME_BYTES];
        uint8_t coded[CODED_BYTES];
        randomFrame(seed, frame);
        codedField(frame, coded);

        for (size_t bit = 0; bit < CODED_BITS; bit++) {
            uint8_t received[CODED_BYTES];
            uint8_t decoded[FRAME_BYTES];
            memcpy(received, coded, sizeof(received));
            flipBit(received, bit);
            decodeField(received, decoded);

            // An error in the uncoded u7 stays there, alone.
            size_t codedErrs, uncodedErrs;
            frameDiff(decoded, frame, codedErrs, uncodedErrs);
            INFO("trial " << trial << " bit " << bit);
            REQUIRE(codedErrs == 0);
            REQUIRE(uncodedErrs <= 1);
        }
    }
}

TEST_CASE("P25 IMBE FEC reports no errors on a clean field", "[p25][imbe][fec]")
{
    uint32_t seed = 0xBABA;
    CAMBEFEC fec;

    for (int trial = 0; trial < 256; trial++) {
        uint8_t frame[FRAME_BYTES];
        uint8_t coded[CODED_BYTES];
        randomFrame(seed, frame);
        codedField(frame, coded);
        REQUIRE(fec.regenerateIMBE(coded) == 0);
    }
}

using CodewordErrors = std::array<uint8_t, CAMBEFEC::IMBE_CODEWORDS>;

static constexpr int UNCODED = -1;
static constexpr std::array<size_t, CAMBEFEC::IMBE_CODEWORDS> CODEWORD_BITS = {
    23, 23, 23, 23, 15, 15, 15,
};
static constexpr size_t GOLAY_WORDS = 4;
static constexpr uint8_t GOLAY_T = 3;

/*
 * Find which codeword each coded bit of a field belongs to, by flipping it
 * alone and asking the FEC where it corrected.
 */
static std::array<int, CODED_BITS> codewordMap(const uint8_t *coded)
{
    CAMBEFEC fec;
    std::array<int, CODED_BITS> map;

    for (size_t bit = 0; bit < CODED_BITS; bit++) {
        uint8_t received[CODED_BYTES];
        CodewordErrors errs;
        memcpy(received, coded, sizeof(received));
        flipBit(received, bit);
        fec.regenerateIMBE(received, NULL, errs.data());

        map[bit] = UNCODED;
        for (size_t cw = 0; cw < errs.size(); cw++) {
            if (errs[cw] != 0)
                map[bit] = static_cast<int>(cw);
        }
    }

    return map;
}

TEST_CASE("P25 IMBE FEC counts the corrected bits of each codeword",
          "[p25][imbe][fec]")
{
    uint32_t seed = 0xE0E7;
    CAMBEFEC fec;

    uint8_t frame[FRAME_BYTES];
    uint8_t coded[CODED_BYTES];
    randomFrame(seed, frame);
    codedField(frame, coded);
    const auto map = codewordMap(coded);

    SECTION("every codeword has its size, u7 seven uncoded bits")
    {
        for (size_t cw = 0; cw < CAMBEFEC::IMBE_CODEWORDS; cw++) {
            size_t n = 0;
            for (const int m : map)
                n += (m == static_cast<int>(cw)) ? 1 : 0;
            REQUIRE(n == CODEWORD_BITS[cw]);
        }
        size_t uncoded = 0;
        for (const int m : map)
            uncoded += (m == UNCODED) ? 1 : 0;
        REQUIRE(uncoded == FRAME_BITS - U7_START);
    }

    SECTION("full correction capability, counted per codeword")
    {
        for (int trial = 0; trial < 2000; trial++) {
            // Up to three errors in each Golay word, up to one in each
            // Hamming word, at random positions.
            CodewordErrors want = {};
            for (size_t cw = 0; cw < want.size(); cw++) {
                const uint8_t t = (cw < GOLAY_WORDS) ? GOLAY_T : 1;
                want[cw] = static_cast<uint8_t>(lcg(seed) % (t + 1));
            }

            uint8_t received[CODED_BYTES];
            memcpy(received, coded, sizeof(received));
            CodewordErrors placed = {};
            while (placed != want) {
                const size_t bit = lcg(seed) % CODED_BITS;
                const int cw = map[bit];
                if ((cw == UNCODED) || (placed[cw] == want[cw]))
                    continue;
                const uint8_t mask = 0x80 >> (bit % 8);
                if (((received[bit / 8] ^ coded[bit / 8]) & mask) != 0)
                    continue;
                flipBit(received, bit);
                placed[cw]++;
            }

            unsigned int total = 0;
            for (const uint8_t e : want)
                total += e;

            CodewordErrors got;
            REQUIRE(fec.regenerateIMBE(received, NULL, got.data()) == total);
            REQUIRE(got == want);
            REQUIRE(memcmp(received, coded, sizeof(coded)) == 0);
        }
    }
}

TEST_CASE("P25 IMBE FEC reports the errors of each frame of an LDU",
          "[p25][imbe][fec]")
{
    // Where CP25Audio places the nine fields of an LDU.
    static constexpr unsigned int FIELD_STARTS[CP25Audio::IMBE_FRAMES] = {
        114, 262, 452, 640, 830, 1020, 1208, 1398, 1578,
    };

    uint32_t seed = 0x1D11;
    CP25Audio audio;
    uint8_t ldu[LDU_BYTES] = {};

    for (size_t n = 0; n < CP25Audio::IMBE_FRAMES; n++) {
        uint8_t frame[FRAME_BYTES];
        randomFrame(seed, frame);
        audio.encode(ldu, frame, n);
    }

    // One error in the first coded bit of every odd frame: the
    // interleaver puts c0's first bit there.
    for (size_t n = 1; n < CP25Audio::IMBE_FRAMES; n += 2)
        flipBit(ldu, FIELD_STARTS[n]);

    uint8_t errs[CP25Audio::IMBE_FRAMES][CAMBEFEC::IMBE_CODEWORDS];
    REQUIRE(audio.process(ldu, NULL, errs) == 4);
    for (size_t n = 0; n < CP25Audio::IMBE_FRAMES; n++) {
        INFO("frame " << n);
        REQUIRE(errs[n][0] == (n % 2));
        for (size_t cw = 1; cw < CAMBEFEC::IMBE_CODEWORDS; cw++)
            REQUIRE(errs[n][cw] == 0);
    }
}
