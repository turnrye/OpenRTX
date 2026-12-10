/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

#include "protocols/modem/Gmsk.hpp"

using namespace Modem;

/* Samples per bit of the TX and RX filters. */
static constexpr size_t TX_SPS = 10;

/* Largest error accepted on a sum of taps. */
static constexpr float TOLERANCE = 1e-4f;

/**
 * Tell whether two values are within TOLERANCE of each other.
 */
static bool near(const float a, const float b)
{
    const float d = a - b;
    return (d < TOLERANCE) && (d > -TOLERANCE);
}

template <size_t N>
static bool symmetric(const std::array<float, N> &taps)
{
    for (size_t i = 0; i < (N / 2); i++) {
        if (taps[i] != taps[N - 1 - i])
            return false;
    }

    return true;
}

TEST_CASE("GMSK TX pulse settles a run of bits at unit level", "[gmsk]")
{
    /* Whatever the phase, one tap a bit adds up to one. */
    for (size_t phase = 0; phase < TX_SPS; phase++) {
        float sum = 0.0f;
        for (size_t i = phase; i < GMSK_TX_TAPS_48K.size(); i += TX_SPS)
            sum += GMSK_TX_TAPS_48K[i];

        REQUIRE(near(sum, 1.0f));
    }
}

TEST_CASE("GMSK filters are symmetric with a peak in the middle", "[gmsk]")
{
    REQUIRE(symmetric(GMSK_TX_TAPS_48K));
    REQUIRE(symmetric(GMSK_RX_TAPS_24K));

    const size_t txMid = GMSK_TX_TAPS_48K.size() / 2;
    const size_t rxMid = GMSK_RX_TAPS_24K.size() / 2;
    for (size_t i = 0; i < txMid; i++)
        REQUIRE(GMSK_TX_TAPS_48K[i] < GMSK_TX_TAPS_48K[i + 1]);
    for (size_t i = 0; i < rxMid; i++)
        REQUIRE(GMSK_RX_TAPS_24K[i] < GMSK_RX_TAPS_24K[i + 1]);
}

TEST_CASE("GMSK RX filter has unity gain at DC", "[gmsk]")
{
    float sum = 0.0f;
    for (const float tap : GMSK_RX_TAPS_24K)
        sum += tap;

    REQUIRE(near(sum, 1.0f));
}

TEST_CASE("GMSK bits go out least significant first", "[gmsk]")
{
    static constexpr std::array<int8_t, 8> BITS_0x2D = {
        +1, -1, +1, +1, -1, +1, -1, -1,
    };

    REQUIRE(byteToBitsLsbFirst(0x2D) == BITS_0x2D);
    for (const int8_t s : byteToBitsLsbFirst(0x00))
        REQUIRE(s == -1);
    for (const int8_t s : byteToBitsLsbFirst(0xFF))
        REQUIRE(s == +1);
}
