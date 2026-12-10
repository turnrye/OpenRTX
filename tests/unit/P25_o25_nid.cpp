/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * o25 Network Identifier: BCH(63,16) t=11 encode/decode, raw frame layout.
 */

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <random>
#include <vector>
#include "protocols/P25/modem/Nid.hpp"

using namespace P25;

static uint32_t lcg(uint32_t &s)
{
    s = 0x41C64E6D * s + 0x3039;
    return s >> 16;
}

static const uint8_t duids[] = { Nid::DUID_HDU,  Nid::DUID_TDU,  Nid::DUID_LDU1,
                                 Nid::DUID_TSDU, Nid::DUID_LDU2, Nid::DUID_PDU,
                                 Nid::DUID_TDULC };

TEST_CASE("NID encode/decode round trip", "[p25][o25][nid]")
{
    const uint16_t nacs[] = { 0x000, 0x125, 0x293, 0x5A5, 0xF7E, 0xFFF };
    for (uint16_t nac : nacs) {
        for (uint8_t duid : duids) {
            uint8_t nid[8];
            Nid::encode(nac, duid, nid);

            // TIA-102.BAAC DUID parity: set on the voice units only
            const bool want = (duid == Nid::DUID_LDU1
                               || duid == Nid::DUID_LDU2);
            CHECK(((nid[7] & 0x01) != 0) == want);

            // The all-ones word is rejected, see below.
            if ((nac == 0xFFF) && (duid == Nid::DUID_TDULC))
                continue;

            uint16_t rnac = 0xFFFF;
            uint8_t rduid = 0xFF;
            REQUIRE(Nid::decode(nid, rnac, rduid) == true);
            CHECK(rnac == nac);
            CHECK(rduid == duid);
        }
    }
}

/*
 * NID formed by a run of one symbol: the dibit repeated 32 times (TIA dibit
 * map, 01 = +3, 00 = +1, 10 = -1, 11 = -3).
 */
static void constantRun(const uint8_t dibit, uint8_t *nid)
{
    const uint8_t byte = static_cast<uint8_t>(dibit * 0x55);
    memset(nid, byte, Nid::BYTES);
}

TEST_CASE("NID rejects the all-ones word", "[p25][o25][nid]")
{
    uint8_t nid[Nid::BYTES];
    uint16_t nac;
    uint8_t duid;
    uint8_t rel[64];
    memset(rel, 255, sizeof(rel));

    SECTION("All ones, with and without reliabilities")
    {
        memset(nid, 0xFF, sizeof(nid));
        CHECK(Nid::decode(nid, nac, duid) == false);
        CHECK(Nid::decode(nid, nac, duid, rel) == false);

        // The parity bit is ignored: the encoded word is rejected too.
        Nid::encode(0xFFF, Nid::DUID_TDULC, nid);
        CHECK(Nid::decode(nid, nac, duid) == false);
    }

    SECTION("Words the decoder corrects onto all ones")
    {
        // Up to eleven errors: the hard decoder lands on all ones.
        uint32_t rng = 0xF00D;
        for (int errors = 1; errors <= 11; errors++) {
            memset(nid, 0xFF, sizeof(nid));
            for (int e = 0; e < errors; e++) {
                // Distinct positions inside the 63-bit codeword
                const int p = (lcg(rng) % 5) + (5 * e);
                nid[p / 8] ^= 0x80 >> (p % 8);
            }
            INFO(errors << " errors");
            CHECK(Nid::decode(nid, nac, duid) == false);
        }

        // Twelve errors, two of them on the least reliable bits: the
        // Chase flips would pull the word onto all ones.
        memset(nid, 0xFF, sizeof(nid));
        memset(rel, 200, sizeof(rel));
        for (int e = 0; e < 12; e++) {
            const int p = 5 * e;
            nid[p / 8] ^= 0x80 >> (p % 8);
        }
        rel[0] = 0;
        rel[5] = 1;
        CHECK(Nid::decode(nid, nac, duid, rel) == false);
    }

    SECTION("Runs of one symbol")
    {
        // -3: the all-ones word, rejected.
        constantRun(0x3, nid);
        CHECK(Nid::decode(nid, nac, duid) == false);

        // +1: the all-zeros word, NAC $000 with an HDU. A valid codeword
        // that clicks do not produce (they slice to the outer levels): it
        // is left to decode.
        constantRun(0x0, nid);
        REQUIRE(Nid::decode(nid, nac, duid) == true);
        CHECK(nac == 0x000);
        CHECK(duid == Nid::DUID_HDU);

        // +3 and -1: alternating bits, too far from any codeword.
        constantRun(0x1, nid);
        CHECK(Nid::decode(nid, nac, duid) == false);
        constantRun(0x2, nid);
        CHECK(Nid::decode(nid, nac, duid) == false);
    }

    SECTION("Every other NAC still decodes with a TDULC")
    {
        const uint16_t nacs[] = { 0x000, 0x293, 0xF7E, 0xF7F, 0xFFE };
        for (uint16_t n : nacs) {
            Nid::encode(n, Nid::DUID_TDULC, nid);
            REQUIRE(Nid::decode(nid, nac, duid) == true);
            CHECK(nac == n);
        }

        // NAC $FFF with any other DUID is not the all-ones word.
        for (uint8_t d : duids) {
            if (d == Nid::DUID_TDULC)
                continue;
            Nid::encode(0xFFF, d, nid);
            REQUIRE(Nid::decode(nid, nac, duid) == true);
            CHECK(duid == d);
        }
    }
}

TEST_CASE("NID codeword matches the reference BCH encoder", "[p25][o25][nid]")
{
    /*
     * Golden vectors from the G4KLX/MMDVM CBCH encoder (Morelos-Zaragoza
     * LFSR implementation), BCH codeword bits 0..62; the parity bit is
     * cleared in the vectors and ignored in the comparison.
     */
    struct Golden {
        uint16_t nac;
        uint8_t duid;
        uint8_t bytes[8];
    };
    static const Golden golden[] = {
        { 0x293, 0x5, { 0x29, 0x35, 0x55, 0xEF, 0x2C, 0x65, 0x34, 0x36 } },
        { 0x125, 0x0, { 0x12, 0x50, 0xE7, 0xA2, 0xED, 0xF9, 0x83, 0x56 } },
        { 0xFFF, 0xF, { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE } },
        { 0x000, 0x3, { 0x00, 0x03, 0x36, 0x4C, 0x2F, 0x74, 0xEC, 0xAC } },
        { 0x5A5, 0xA, { 0x5A, 0x5A, 0x12, 0xCC, 0x18, 0x1C, 0x4F, 0x36 } },
    };

    for (const auto &g : golden) {
        uint8_t nid[8];
        Nid::encode(g.nac, g.duid, nid);
        INFO("nac " << g.nac << " duid " << (int)g.duid);
        for (int i = 0; i < 7; i++)
            CHECK(nid[i] == g.bytes[i]);
        CHECK((nid[7] & 0xFE) == g.bytes[7]);
    }
}

TEST_CASE("NID matches off-air factory transmitters", "[p25][o25][nid]")
{
    /*
     * Captured off air from a factory EF Johnson subscriber on NAC $293
     * (bench captures of 2026-11-06; 59/59 frames pass OP25's strict
     * DUID/parity validation). Byte-exact including the parity bit: the
     * BCH part agrees with the G4KLX/MMDVM vectors above, the parity bit
     * follows the TIA DUID class.
     */
    struct Golden {
        uint8_t duid;
        uint8_t bytes[8];
    };
    static const Golden golden[] = {
        { Nid::DUID_HDU, { 0x29, 0x30, 0x0F, 0x3B, 0x5D, 0xF8, 0x01, 0xC2 } },
        { Nid::DUID_LDU1, { 0x29, 0x35, 0x55, 0xEF, 0x2C, 0x65, 0x34, 0x37 } },
        { Nid::DUID_LDU2, { 0x29, 0x3A, 0xBA, 0x93, 0xBE, 0xC2, 0x6A, 0x2B } },
        { Nid::DUID_TDU, { 0x29, 0x33, 0x39, 0x77, 0x72, 0x8C, 0xED, 0x6E } },
    };

    for (const auto &g : golden) {
        uint8_t nid[8];
        Nid::encode(0x293, g.duid, nid);
        INFO("duid " << (int)g.duid);
        for (int i = 0; i < 8; i++)
            CHECK(nid[i] == g.bytes[i]);
    }
}

TEST_CASE("NID corrects up to eleven bit errors", "[p25][o25][nid]")
{
    uint32_t rng = 0xC0FFEE;
    for (int trial = 0; trial < 400; trial++) {
        uint16_t nac = lcg(rng) & 0xFFF;
        uint8_t duid = duids[lcg(rng) % 7];
        int errors = 1 + (lcg(rng) % 11);

        uint8_t nid[8];
        Nid::encode(nac, duid, nid);

        // Distinct error positions within the 63-bit codeword
        std::vector<int> pos;
        while ((int)pos.size() < errors) {
            int p = lcg(rng) % 63;
            bool dup = false;
            for (int q : pos)
                dup |= (q == p);
            if (!dup)
                pos.push_back(p);
        }
        for (int p : pos)
            nid[p / 8] ^= 0x80 >> (p % 8);

        uint16_t rnac;
        uint8_t rduid;
        INFO("trial " << trial << ": nac " << nac << " duid " << (int)duid
                      << " errors " << errors);
        REQUIRE(Nid::decode(nid, rnac, rduid) == true);
        CHECK(rnac == nac);
        CHECK(rduid == duid);
    }
}

TEST_CASE("NID rejects random words", "[p25][o25][nid]")
{
    uint32_t rng = 0xBADC0DE;
    int accepted = 0;
    for (int trial = 0; trial < 2000; trial++) {
        uint8_t nid[8];
        for (int i = 0; i < 8; i++)
            nid[i] = lcg(rng) & 0xFF;
        uint16_t nac;
        uint8_t duid;
        if (Nid::decode(nid, nac, duid))
            accepted++;
    }
    // 2^16 codewords, radius-11 spheres in 2^63 words: ~0.1% false accepts
    CHECK(accepted < 20);
}

TEST_CASE("NID raw frame layout skips the status symbol", "[p25][o25][nid]")
{
    uint8_t nid[8];
    Nid::encode(0x293, Nid::DUID_LDU1, nid);

    // Raw frame: FS (bits 0..47), NID bits 48..69, status symbol 70..71,
    // NID bits 72..113.
    uint8_t frame[15];
    memset(frame, 0, sizeof(frame));
    Nid::toFrame(nid, frame);

    // Status symbol position must be untouched (left zero) and the NID bits
    // must straddle it.
    CHECK((frame[8] & 0x03) == 0);

    // Mark the status symbol with the "inbound channel busy" dibit (11):
    // extraction must ignore it.
    frame[8] |= 0x03;

    uint8_t back[8];
    Nid::fromFrame(frame, back);
    for (int i = 0; i < 8; i++)
        CHECK(back[i] == nid[i]);
}

/*
 * Soft-decision Chase decoding over the actual dibit channel: each codeword
 * bit is transmitted as its dibit, corrupted by Gaussian deviation noise,
 * sliced exactly like Demodulator::quantize (deviation unit du = 1), and
 * accompanied by the boundary-margin reliabilities Demodulator::softDibit
 * produces. The dibit channel couples bit errors the way the air does:
 * outer-vs-inner mistakes hit only the second bit, sign mistakes both.
 */
TEST_CASE("NID Chase decode over a soft dibit channel", "[p25][o25][nid][soft]")
{
    struct Res {
        double hardFail;
        double hardWrong;
        double chaseFail;
        double wrong;
    };

    auto run = [](float sigma, int trials, uint32_t seed) -> Res {
        std::mt19937 rng(seed);
        std::normal_distribution<float> noise(0.0f,
                                              sigma > 0.0f ? sigma : 1.0f);
        int hardFail = 0;
        int hardWrong = 0;
        int chaseFail = 0;
        int wrong = 0;

        for (int t = 0; t < trials; t++) {
            const uint16_t nac = static_cast<uint16_t>(rng() & 0x0FFF);
            const uint8_t duid =
                duids[rng() % (sizeof(duids) / sizeof(duids[0]))];
            uint8_t nid[8];
            Nid::encode(nac, duid, nid);

            uint8_t rx[8] = { 0 };
            uint8_t rel[64];
            // Each symbol carries two codeword bits: the first decides the
            // sign (about zero), the second outer-vs-inner (about +-2).
            for (unsigned k = 0; k < 32; k++) {
                const bool b1 = (nid[(2 * k) >> 3] >> (7 - ((2 * k) & 7))) & 1;
                const bool b2 =
                    (nid[(2 * k + 1) >> 3] >> (7 - ((2 * k + 1) & 7))) & 1;
                // TIA dibit map: 01 = +3, 00 = +1, 10 = -1, 11 = -3
                const float level = b1 ? (b2 ? -3.0f : -1.0f) :
                                         (b2 ? 3.0f : 1.0f);
                const float v = sigma > 0.0f ? level + noise(rng) : level;

                const int8_t s = (v > 2.0f)  ? 3 :
                                 (v < -2.0f) ? -3 :
                                               ((v > 0.0f) ? 1 : -1);
                const bool d1 = (s < 0);
                const bool d2 = (s == 3 || s == -3);
                if (d1)
                    rx[(2 * k) >> 3] |= static_cast<uint8_t>(0x80
                                                             >> ((2 * k) & 7));
                if (d2)
                    rx[(2 * k + 1) >> 3] |=
                        static_cast<uint8_t>(0x80 >> ((2 * k + 1) & 7));

                // softDibit margins with du = 1, zero = 0.
                const float mag = std::fabs(v);
                const float msbMargin = mag;
                const float lsbMargin = std::fabs(mag - 2.0f);
                rel[2 * k] = static_cast<uint8_t>(
                    msbMargin > 1.0f ? 255.0f : msbMargin * 255.0f);
                rel[2 * k + 1] = static_cast<uint8_t>(
                    lsbMargin > 1.0f ? 255.0f : lsbMargin * 255.0f);
            }

            uint16_t nac2;
            uint8_t duid2;
            if (!Nid::decode(rx, nac2, duid2, nullptr))
                hardFail += 1;
            else if (nac2 != nac || duid2 != duid)
                hardWrong += 1;

            bool chase = Nid::decode(rx, nac2, duid2, rel);
            if (!chase)
                chaseFail += 1;
            else if (nac2 != nac || duid2 != duid)
                wrong += 1;
        }
        return { hardFail / static_cast<double>(trials),
                 hardWrong / static_cast<double>(trials),
                 chaseFail / static_cast<double>(trials),
                 wrong / static_cast<double>(trials) };
    };

    // Noiseless: both perfect, Chase never changes a good decode.
    const Res clean = run(0.0f, 500, 1);
    REQUIRE(clean.hardFail == 0.0);
    REQUIRE(clean.chaseFail == 0.0);
    REQUIRE(clean.wrong == 0.0);

    // Just past the hard decoder's knee: Chase must strictly reduce
    // uncorrectable NIDs and must not fabricate wrong ones.
    const Res noisy = run(1.5f, 3000, 7);
    INFO("hardFail=" << noisy.hardFail << " hardWrong=" << noisy.hardWrong
                     << " chaseFail=" << noisy.chaseFail
                     << " chaseWrong=" << noisy.wrong);
    REQUIRE(noisy.hardFail > 0.01);
    REQUIRE(noisy.chaseFail < noisy.hardFail);
    // Chase must not be a lie factory: its wrong-decode rate stays within
    // half a point of the hard decoder's own wrong-decode rate.
    REQUIRE(noisy.wrong < noisy.hardWrong + 0.005);
}
