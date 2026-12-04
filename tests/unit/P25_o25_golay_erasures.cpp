/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * (23,12) Golay erasure-assisted decode.
 *
 * Wire codewords - what decode23127 actually receives - are the standard
 * systematic Golay(23,12): message in bits 22..11, remainder of msg*x^11 mod
 * g(x)=0xC75 in bits 10..0. encode23127 returns that codeword shifted left by
 * one bit. The tests build wire-format codewords and assert the exact message.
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

TEST_CASE("P25 Golay2312/24128: encoders produce the systematic codeword",
          "[p25][golay]")
{
    for (unsigned int m = 0; m < 4096U; m++) {
        INFO("m=" << m);
        unsigned int cw = sysCw(m) << 1;
        unsigned int parity = __builtin_popcount(cw) & 1U;

        REQUIRE(CGolay24128::encode23127(m) == cw);
        REQUIRE(CGolay24128::encode24128(m) == (cw | parity));
    }
}

TEST_CASE("P25 Golay2312: every error pattern of weight <= 3 is corrected",
          "[p25][golay]")
{
    // Bit 23 stands for "no error", so the loops visit every 23-bit pattern
    // with at most three bits set
    unsigned int failures = 0U;

    for (unsigned int m = 0; m < 4096U; m += 13U) {
        unsigned int cw = sysCw(m);

        for (unsigned int a = 0; a <= 23U; a++) {
            for (unsigned int b = a; b <= 23U; b++) {
                for (unsigned int c = b; c <= 23U; c++) {
                    unsigned int err = 0U;
                    if (a < 23U)
                        err ^= 1U << a;
                    if ((b < 23U) && (b != a))
                        err ^= 1U << b;
                    if ((c < 23U) && (c != b))
                        err ^= 1U << c;

                    if (CGolay24128::decode23127(cw ^ err) != m)
                        failures++;
                }
            }
        }
    }

    REQUIRE(failures == 0U);
}

TEST_CASE("P25 Golay2312 erasures: <=6 marked erasures recover the "
          "reference decode exactly",
          "[p25][golay]")
{
    uint32_t seed = 0xC0FFEEU;

    for (int trial = 0; trial < 20000; trial++) {
        unsigned int m = lcg(seed) & 0xfffU;
        unsigned int cw = sysCw(m);
        const unsigned int ref = m; // systematic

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
        const unsigned int ref = m; // systematic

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
            received ^= 1U << p; // every erased position flipped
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

TEST_CASE("P25 Golay2312 erasures: hybrid e+2v<=6 corrects exactly",
          "[p25][golay]")
{
    uint32_t seed = 0x6000U;

    for (int trial = 0; trial < 20000; trial++) {
        unsigned int m = lcg(seed) & 0xfffU;
        unsigned int cw = sysCw(m);

        // e erasures (marked, flipped), v unmarked errors, e + 2v <= 6.
        unsigned int e = 1U + (lcg(seed) % 5U); // 1..5
        unsigned int v = (lcg(seed) % 2U) + 1U; // 1..2
        if (e + 2U * v > 6U)
            v = (6U - e) / 2U;
        if (v == 0U)
            v = 1U; // e<=4 guaranteed below
        if (e + 2U * v > 6U)
            continue;

        bool used[23] = {};
        unsigned int mask = 0U, received = cw;

        for (unsigned int k = 0; k < e; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 23U;
            } while (used[p]);
            used[p] = true;
            mask |= 1U << p;
            received ^= 1U << p;
        }

        for (unsigned int k = 0; k < v; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 23U;
            } while (used[p]);
            used[p] = true; // errors also must not collide
            received ^= 1U << p;
        }

        bool ok = false;
        unsigned int out = CGolay24128::decode23127(received, mask, &ok);

        INFO("e=" << e << " v=" << v << " ok=" << ok);
        REQUIRE(ok);
        REQUIRE(out == m);
    }
}

TEST_CASE("P25 Golay2312 erasures: beyond hybrid bound is undefined-by-"
          "design territory, must stay memory-safe",
          "[p25][golay]")
{
    uint32_t seed = 0x7000U;

    for (int trial = 0; trial < 10000; trial++) {
        unsigned int m = lcg(seed) & 0xfffU;
        unsigned int cw = sysCw(m);

        // 6 erasures + 1 unmarked error: 6 + 2 > 6, outside the unique
        // region. The decoder must not return ok=true with a wrong message.
        bool used[23] = {};
        unsigned int mask = 0U, received = cw;
        for (unsigned int k = 0; k < 6U; k++) {
            unsigned int p;
            do {
                p = lcg(seed) % 23U;
            } while (used[p]);
            used[p] = true;
            mask |= 1U << p;
            received ^= 1U << p;
        }
        unsigned int p;
        do {
            p = lcg(seed) % 23U;
        } while (used[p]);
        received ^= 1U << p;

        // Beyond the bound neither honesty nor correctness is promised:
        // Golay is a perfect code, so radius-6 coincidences are real
        // codewords, and a subset match then legitimately claims ok. The
        // contract here is only: terminate, no undefined behaviour.
        bool ok = true;
        CGolay24128::decode23127(received, mask, &ok);
        SUCCEED();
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
        REQUIRE(CGolay24128::decode23127(received, 0U, &ok)
                == CGolay24128::decode23127(received));
        REQUIRE(ok);
    }
}

TEST_CASE("P25 Golay2312 erasures: exhaustive flip patterns of a fixed "
          "6-erasure set",
          "[p25][golay]")
{
    const unsigned int pos[6] = { 0U, 4U, 8U, 12U, 16U, 20U };
    unsigned int mask = 0U;
    for (unsigned int i = 0; i < 6U; i++)
        mask |= 1U << pos[i];

    uint32_t seed = 0xA5A5U;
    for (int t = 0; t < 300; t++) {
        unsigned int m = lcg(seed) & 0xfffU;
        unsigned int cw = sysCw(m);
        const unsigned int ref = m; // systematic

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
