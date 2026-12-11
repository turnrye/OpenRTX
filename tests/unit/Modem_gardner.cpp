/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

#include "protocols/modem/GardnerTed.hpp"

using namespace Modem;

static constexpr size_t NUM_SYMBOLS = 4000;
static constexpr float OUTER = 3.0f;
static constexpr float ROLLOFF = 0.5f;
static constexpr int PULSE_SPAN = 8;

static float raisedCosine(const float t)
{
    if (std::fabs(t) < 1e-6f)
        return 1.0f;

    const float x = 2.0f * ROLLOFF * t;
    if (std::fabs(std::fabs(x) - 1.0f) < 1e-6f)
        return (M_PI / 4.0f) * std::sin(M_PI * t) / (M_PI * t);

    return (std::sin(M_PI * t) / (M_PI * t))
         * (std::cos(M_PI * ROLLOFF * t) / (1.0f - x * x));
}

/*
 * A 4-level eye: random +-1, +-3 symbols shaped by a raised cosine, read at
 * any instant, in symbols.
 */
static float eye(const std::vector<float> &symbols, const float t)
{
    const int centre = static_cast<int>(std::lround(t));
    float value = 0.0f;
    for (int k = centre - PULSE_SPAN; k <= centre + PULSE_SPAN; k++) {
        if ((k >= 0) && (k < static_cast<int>(symbols.size())))
            value += symbols[k] * raisedCosine(t - k);
    }

    return value;
}

static std::vector<float> randomSymbols()
{
    static constexpr float LEVELS[] = { -3.0f, -1.0f, 1.0f, 3.0f };
    std::mt19937 rng(42);
    std::vector<float> symbols;
    for (size_t i = 0; i < NUM_SYMBOLS; i++)
        symbols.push_back(LEVELS[rng() & 3]);

    return symbols;
}

/*
 * Mean detector output with the sampling instant offset by a fraction of a
 * symbol, positive when late.
 */
static float meanError(const std::vector<float> &symbols, const float offset,
                       const float zero = 0.0f)
{
    float sum = 0.0f;
    size_t count = 0;
    for (size_t k = PULSE_SPAN + 1; k < (symbols.size() - PULSE_SPAN); k++) {
        const float t = k + offset;
        sum += GardnerTed::error(eye(symbols, t) + zero,
                                 eye(symbols, t - 0.5f) + zero,
                                 eye(symbols, t - 1.0f) + zero, zero, OUTER);
        count += 1;
    }

    return sum / count;
}

TEST_CASE("Gardner TED error follows the timing offset", "[modem][gardner]")
{
    const auto symbols = randomSymbols();

    for (float offset : { 0.05f, 0.1f, 0.2f, 0.3f }) {
        INFO("offset " << offset);
        CHECK(meanError(symbols, offset) > 0.0f);
        CHECK(meanError(symbols, -offset) < 0.0f);
    }

    // The same with the baseband on a DC offset
    CHECK(meanError(symbols, 0.1f, 500.0f) > 0.0f);
    CHECK(meanError(symbols, -0.1f, 500.0f) < 0.0f);
}

TEST_CASE("Gardner TED error averages to zero on time", "[modem][gardner]")
{
    const auto symbols = randomSymbols();
    const float late = meanError(symbols, 0.1f);

    CHECK(std::fabs(meanError(symbols, 0.0f)) < (0.05f * late));
}

TEST_CASE("Gardner TED error and correction are bounded", "[modem][gardner]")
{
    CHECK(GardnerTed::error(30.0f, 30.0f, -30.0f, 0.0f, OUTER) == 1.0f);
    CHECK(GardnerTed::error(30.0f, -30.0f, -30.0f, 0.0f, OUTER) == -1.0f);
    CHECK(GardnerTed::error(3.0f, 1.0f, -3.0f, 0.0f, 0.0f) == 0.0f);

    GardnerTed ted(-0.1f);
    CHECK(ted.correction(30.0f, 30.0f, -30.0f, 0.0f, OUTER) == -0.1f);
    CHECK(ted.correction(30.0f, -30.0f, -30.0f, 0.0f, OUTER) == 0.1f);
}
