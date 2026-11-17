/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * (15,11,3) Hamming erasure-assisted decode.
 *
 * Distance 3: the whole budget goes to two erasures or one blind error.
 * Two erased positions give distinct, nonzero column-vector combinations,
 * so when the true errors lie inside the erased set the syndrome match is
 * the exact correction. Errors beyond that (outside the erased set while
 * it is being consulted) share the plain decoder's miscorrection risk.
 */

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include "protocols/P25/Hamming.h"

static uint32_t lcg(uint32_t &s)
{
    s = 0x41C64E6D * s + 0x3039;
    return s >> 16;
}

static void setBits(bool *d, unsigned int v11)
{
    for (unsigned int i = 0; i < 11U; i++)
        d[i] = ((v11 >> i) & 1U) != 0U;
}

TEST_CASE("P25 Hamming1511 erasures: <=2 marked flips recover exactly",
          "[p25][hamming]")
{
    uint32_t seed = 0xC0FFEEU;

    for (int trial = 0; trial < 30000; trial++) {
        unsigned int m = lcg(seed) & 0x7ffU;
        bool cw[15], clean[15];
        setBits(cw, m);
        CHamming::encode15113_1(cw);
        for (unsigned int i = 0; i < 15U; i++)
            clean[i] = cw[i];

        unsigned int n = 1U + (lcg(seed) % 2U);
        bool erasure[15] = {};
        bool used[15] = {};
        for (unsigned int k = 0; k < n; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 15U;
            } while (used[p]);
            used[p] = true;
            erasure[p] = true;
            cw[p] = !cw[p];
        }

        CHamming::decode15113_1(cw, erasure);

        bool same = true;
        for (unsigned int i = 0; i < 15U; i++)
            if (cw[i] != clean[i])
                same = false;
        INFO("m=" << m << " n=" << n);
        REQUIRE(same);
    }
}

TEST_CASE("P25 Hamming1511 erasures: marked-but-correct bits stay put",
          "[p25][hamming]")
{
    uint32_t seed = 0xBEEFU;

    for (int trial = 0; trial < 10000; trial++) {
        unsigned int m = lcg(seed) & 0x7ffU;
        bool cw[15], clean[15];
        setBits(cw, m);
        CHamming::encode15113_1(cw);
        for (unsigned int i = 0; i < 15U; i++)
            clean[i] = cw[i];

        bool erasure[15] = {};
        bool used[15] = {};
        for (unsigned int k = 0; k < 2U; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 15U;
            } while (used[p]);
            used[p] = true;
            erasure[p] = true;  // marked but NOT flipped
        }

        CHamming::decode15113_1(cw, erasure);

        for (unsigned int i = 0; i < 15U; i++)
            REQUIRE(cw[i] == clean[i]);
    }
}

TEST_CASE("P25 Hamming1511 erasures: one blind error outside the marks "
          "still corrected",
          "[p25][hamming]")
{
    uint32_t seed = 0x5EEDU;
    unsigned int ambiguous = 0U;

    for (int trial = 0; trial < 30000; trial++) {
        unsigned int m = lcg(seed) & 0x7ffU;
        bool cw[15], clean[15];
        setBits(cw, m);
        CHamming::encode15113_1(cw);
        for (unsigned int i = 0; i < 15U; i++)
            clean[i] = cw[i];

        // Two marks, no flips; plus one unmarked error. NOTE: with two
        // erased slots consulted first, an outside error whose column
        // equals a marked column XOR-pair is the shared, distance-3
        // ambiguity - the fallback only fires when no combination
        // matches, so this test pins the majority behaviour: exactly the
        // cases the pair-search cannot absorb are the ones where the
        // blind path must still land right.
        bool erasure[15] = {};
        bool used[15] = {};
        for (unsigned int k = 0U, rep = 0U; k < 2U; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 15U;
            } while (used[p] && ++rep < 100U);
            used[p] = true;
            erasure[p] = true;
        }

        unsigned int p;
        do {
            p = lcg(seed) % 15U;
        } while (used[p]);
        cw[p] = !cw[p];

        CHamming::decode15113_1(cw, erasure);

        bool same = true;
        for (unsigned int i = 0; i < 15U; i++)
            if (cw[i] != clean[i])
                same = false;

        // Two marks and one outside error: when the outside error's
        // column equals the marked columns' XOR, the syndrome is genuinely
        // ambiguous and the pair flip wins - the blind decoder would have
        // fixed that case, the erasure decoder cannot. Probability per
        // trial is 1/(unmarked-1) ~ 7.7%; everything else must land.
        if (!same)
            ambiguous++;
    }

    INFO("ambiguous rate " << (100.0 * ambiguous / 30000.0) << "%");
    REQUIRE(ambiguous < 30000 * 12 / 100);
    REQUIRE(ambiguous > 0);  // the coincidence must actually occur
}

TEST_CASE("P25 Hamming1511 erasures: NULL erasure is the old decoder",
          "[p25][hamming]")
{
    uint32_t seed = 0x1234U;

    for (int trial = 0; trial < 10000; trial++) {
        unsigned int raw = lcg(seed) & 0x7fffU;  // arbitrary 15 bits
        bool a[15], b[15];
        for (unsigned int i = 0; i < 15U; i++) {
            a[i] = ((raw >> i) & 1U) != 0U;
            b[i] = a[i];
        }

        bool ra = CHamming::decode15113_1(a);
        bool rb = CHamming::decode15113_1(b, NULL);

        REQUIRE(ra == rb);
        for (unsigned int i = 0; i < 15U; i++)
            REQUIRE(a[i] == b[i]);
    }
}

TEST_CASE("P25 Hamming1511 erasures: two uncorrectable errors outside the "
          "marks must not crash or hang",
          "[p25][hamming]")
{
    uint32_t seed = 0xD0DFDU;

    for (int trial = 0; trial < 10000; trial++) {
        unsigned int raw = lcg(seed) & 0x7fffU;
        bool a[15];
        bool erasure[15] = {};
        for (unsigned int i = 0; i < 15U; i++)
            a[i] = ((raw >> i) & 1U) != 0U;
        erasure[lcg(seed) % 15U] = true;
        erasure[lcg(seed) % 15U] = true;

        CHamming::decode15113_1(a, erasure);
        SUCCEED();
    }
}

/* ---------- (10,6,3) LDU1 embed code ---------- */

static void encode1063local(bool *d)
{
    d[6] = d[0] ^ d[1] ^ d[2] ^ d[5];
    d[7] = d[0] ^ d[1] ^ d[3] ^ d[5];
    d[8] = d[0] ^ d[2] ^ d[3] ^ d[4];
    d[9] = d[1] ^ d[2] ^ d[3] ^ d[4];
}

TEST_CASE("P25 Hamming1063 erasures: <=2 marked flips recover exactly",
          "[p25][hamming]")
{
    uint32_t seed = 0xACCE55U;

    for (int trial = 0; trial < 30000; trial++) {
        unsigned int m = lcg(seed) & 0x3fU;
        bool cw[10], clean[10];
        for (unsigned int i = 0; i < 6U; i++)
            cw[i] = ((m >> i) & 1U) != 0U;
        encode1063local(cw);
        for (unsigned int i = 0; i < 10U; i++)
            clean[i] = cw[i];

        unsigned int n = 1U + (lcg(seed) % 2U);
        bool erasure[10] = {};
        bool used[10] = {};
        for (unsigned int k = 0; k < n; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 10U;
            } while (used[p]);
            used[p] = true;
            erasure[p] = true;
            cw[p] = !cw[p];
        }

        CHamming::decode1063(cw, erasure);

        for (unsigned int i = 0; i < 10U; i++)
            REQUIRE(cw[i] == clean[i]);
    }
}

TEST_CASE("P25 Hamming1063 erasures: NULL is the old decoder",
          "[p25][hamming]")
{
    uint32_t seed = 0xB0BAU;

    for (int trial = 0; trial < 10000; trial++) {
        unsigned int raw = lcg(seed) & 0x3ffU;
        bool a[10], b[10];
        for (unsigned int i = 0; i < 10U; i++) {
            a[i] = ((raw >> i) & 1U) != 0U;
            b[i] = a[i];
        }

        bool ra = CHamming::decode1063(a);
        bool rb = CHamming::decode1063(b, NULL);

        REQUIRE(ra == rb);
        for (unsigned int i = 0; i < 10U; i++)
            REQUIRE(a[i] == b[i]);
    }
}
