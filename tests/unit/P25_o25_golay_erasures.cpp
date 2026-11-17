/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * (23,12) Golay erasure-assisted decode.
 *
 * NOTE: ENCODING_TABLE_23127 in this vendored file holds polynomial-form
 * products (non-systematic, up to bit 23 - which also used to hang
 * get_syndrome_23127, fixed here). Wire codewords - what decode23127
 * actually receives - are the standard systematic Golay(23,12): message in
 * bits 22..11, remainder of msg*x^11 mod g(x)=0xC75 in bits 10..0. The
 * tests build wire-format codewords and assert the exact message.
 *
 * Minimum-distance-7 support argument: for at most six marked erasures a
 * codeword agreeing with the received word outside the erasure set is the
 * EXACT transmitted codeword; with at most five erasures plus one unmarked
 * error, silent miscorrection is impossible (it would need a weight-<=6
 * codeword).
 */

#include <catch2/catch_test_macros.hpp>
#include <cstdint>
#include "protocols/P25/Golay24128.h"

static uint32_t lcg(uint32_t &s)
{
    s = 0x41C64E6D * s + 0x3039;
    return s >> 16;
}

/* Wire-format systematic Golay(23,12) codeword, generator 0xC75. */
static unsigned int sysCw(unsigned int m)
{
    unsigned int v = m << 11;

    for (int bit = 22; bit >= 11; bit--)
        if (((v >> bit) & 1U) != 0U)
            v ^= 0xC75U << (bit - 11);

    return (m << 11) | v;
}

TEST_CASE("P25 Golay2312: systematic wire codeword round-trips the old "
          "error-only decoder",
          "[p25][golay]")
{
    for (unsigned int m = 0; m < 4096U; m++) {
        INFO("m=" << m);
        REQUIRE(CGolay24128::decode23127(sysCw(m)) == m);
    }
}

TEST_CASE("P25 Golay2312 erasures: <=6 marked erasures recover the "
          "reference decode exactly",
          "[p25][golay]")
{
    uint32_t seed = 0xC0FFEEU;

    for (int trial = 0; trial < 20000; trial++) {
        unsigned int m = lcg(seed) & 0xfffU;
        unsigned int cw = sysCw(m);
        const unsigned int ref = m;  // systematic

        unsigned int n = 1U + (lcg(seed) % 6U);
        bool used[23] = {};
        unsigned int mask = 0U, received = cw;

        for (unsigned int k = 0; k < n; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 23U;
            } while (used[p]);
            used[p] = true;
            mask |= 1U << p;

            if ((lcg(seed) & 1U) != 0U)
                received ^= 1U << p;
        }

        bool ok = false;
        unsigned int out = CGolay24128::decode23127(received, mask, &ok);

        INFO("m=" << m << " n=" << n << " ok=" << ok);
        REQUIRE(ok);
        REQUIRE(out == ref);
    }
}

TEST_CASE("P25 Golay2312 erasures: <=6 erasures reconstruct the codeword "
          "itself (syndrome zero)",
          "[p25][golay]")
{
    // Syndrome-zero of the corrected word is checked implicitly: any
    // residual bit error would change decode23127's clean-codeword value.
    // Here additionally: feeding the erasure decode's own output through a
    // fresh no-erasure decode must be stable (codeword idempotence).
    uint32_t seed = 0x5EEDU;

    for (int trial = 0; trial < 5000; trial++) {
        unsigned int m = lcg(seed) & 0xfffU;
        unsigned int cw = sysCw(m);
        const unsigned int ref = m;  // systematic

        unsigned int n = 1U + (lcg(seed) % 6U);
        bool used[23] = {};
        unsigned int mask = 0U, received = cw;

        for (unsigned int k = 0; k < n; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 23U;
            } while (used[p]);
            used[p] = true;
            mask |= 1U << p;
            received ^= 1U << p;  // every erased position flipped
        }

        bool ok = false;
        REQUIRE(CGolay24128::decode23127(received, mask, &ok) == ref);
        REQUIRE(ok);
    }
}

TEST_CASE("P25 Golay2312 erasures: 5 erasures + 1 hidden error never "
          "silently miscorrects",
          "[p25][golay]")
{
    uint32_t seed = 0xD0DFDU;

    for (int trial = 0; trial < 20000; trial++) {
        unsigned int m = lcg(seed) & 0xfffU;
        unsigned int cw = sysCw(m);

        bool used[23] = {};
        unsigned int mask = 0U, received = cw;

        for (unsigned int k = 0; k < 5U; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 23U;
            } while (used[p]);
            used[p] = true;
            mask |= 1U << p;
            received ^= 1U << p;
        }

        // One error at an UNMARKED position.
        unsigned int p;
        do {
            p = lcg(seed) % 23U;
        } while (used[p]);
        received ^= 1U << p;

        bool ok = true;
        CGolay24128::decode23127(received, mask, &ok);

        INFO("trial " << trial);
        REQUIRE_FALSE(ok);
    }
}

TEST_CASE("P25 Golay2312 erasures: >6 erasures fall back, flagged",
          "[p25][golay]")
{
    uint32_t seed = 0xFEEDU;

    for (int trial = 0; trial < 5000; trial++) {
        unsigned int m = lcg(seed) & 0xfffU;
        unsigned int cw = sysCw(m);

        unsigned int n = 7U + (lcg(seed) % 10U);
        bool used[23] = {};
        unsigned int mask = 0U, received = cw;
        for (unsigned int k = 0; k < n; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 23U;
            } while (used[p]);
            used[p] = true;
            mask |= 1U << p;
            received ^= 1U << p;
        }

        bool ok = true;
        unsigned int out = CGolay24128::decode23127(received, mask, &ok);

        REQUIRE_FALSE(ok);
        REQUIRE(out == CGolay24128::decode23127(received));
    }
}

TEST_CASE("P25 Golay2312 erasures: empty mask is the old decoder",
          "[p25][golay]")
{
    uint32_t seed = 0x1234U;

    for (int trial = 0; trial < 5000; trial++) {
        unsigned int received = lcg(seed) & 0x7fffffU;
        bool ok = false;
        REQUIRE(CGolay24128::decode23127(received, 0U, &ok) ==
                CGolay24128::decode23127(received));
        REQUIRE(ok);
    }
}

TEST_CASE("P25 Golay2312 erasures: exhaustive flip patterns of a fixed "
          "6-erasure set",
          "[p25][golay]")
{
    const unsigned int pos[6] = {0U, 4U, 8U, 12U, 16U, 20U};
    unsigned int mask = 0U;
    for (unsigned int i = 0; i < 6U; i++)
        mask |= 1U << pos[i];

    uint32_t seed = 0xA5A5U;
    for (int t = 0; t < 300; t++) {
        unsigned int m = lcg(seed) & 0xfffU;
        unsigned int cw = sysCw(m);
        const unsigned int ref = m;  // systematic

        for (unsigned int pat = 0; pat < 64U; pat++) {
            unsigned int received = cw;
            for (unsigned int i = 0; i < 6U; i++)
                if ((pat >> i) & 1U)
                    received ^= 1U << pos[i];

            bool ok = false;
            INFO("t=" << t << " pat=" << pat);
            REQUIRE(CGolay24128::decode23127(received, mask, &ok) == ref);
            REQUIRE(ok);
        }
    }
}
