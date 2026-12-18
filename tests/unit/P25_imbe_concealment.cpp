/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * IMBE frame repeat and muting, TIA-102.BABA-A 7.6-7.8: e_R tracking, the
 * per-frame repeat rule, the e_R mute and the consecutive repeat limit.
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>

#include "protocols/P25/ImbeConcealment.hpp"

using namespace P25;

using Action = ImbeConcealment::Action;
using Errors = std::array<uint8_t, ImbeConcealment::CODEWORDS>;

static constexpr Errors CLEAN = {};

// A frame with a valid pitch code (b0 = 0x40) and one with b0 = 208.
static constexpr std::array<uint8_t, ImbeConcealment::FRAME_BYTES> VOICE = {
    0x40, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0, 0x12, 0x30,
};
static constexpr std::array<uint8_t, ImbeConcealment::FRAME_BYTES> BAD_PITCH = {
    0xD0, 0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0, 0x12, 0x30,
};

/*
 * Errors with e_0 in the first codeword and the rest spread so that the
 * total is e_T.
 */
static Errors errors(uint8_t e0, uint8_t total)
{
    Errors e = {};
    e[0] = e0;
    uint8_t left = total - e0;
    for (size_t i = 1; (i < e.size()) && (left > 0); i++) {
        const uint8_t n = (left > 3) ? 3 : left;
        e[i] = n;
        left -= n;
    }
    return e;
}

/*
 * Set b0 of a frame: bits 7-2 at the top of byte 0, bits 1-0 as frame bits
 * 85 and 86.
 */
static std::array<uint8_t, ImbeConcealment::FRAME_BYTES> withPitch(uint8_t b0)
{
    auto f = VOICE;
    f[0] = (f[0] & 0x03) | (b0 & 0xFC);
    f[10] = (f[10] & 0xF9) | ((b0 & 0x03) << 1);
    return f;
}

static double rate(const ImbeConcealment &c)
{
    return static_cast<double>(c.errorRate()) / ImbeConcealment::RATE_ONE;
}

TEST_CASE("IMBE concealment plays clean frames", "[p25][imbe][conceal]")
{
    ImbeConcealment c;

    for (int i = 0; i < 100; i++)
        REQUIRE(c.update(VOICE.data(), CLEAN.data()) == Action::PLAY);
    REQUIRE(c.errorRate() == 0);
    REQUIRE(c.repeats() == 0);
}

TEST_CASE("IMBE concealment mutes when there is nothing to repeat",
          "[p25][imbe][conceal]")
{
    ImbeConcealment c;

    REQUIRE(c.update(BAD_PITCH.data(), CLEAN.data()) == Action::MUTE);
    REQUIRE(c.update(VOICE.data(), errors(3, 12).data()) == Action::MUTE);
    REQUIRE(c.repeats() == 2);
    REQUIRE(c.update(VOICE.data(), CLEAN.data()) == Action::PLAY);
    REQUIRE(c.repeats() == 0);
}

TEST_CASE("IMBE concealment repeats on an invalid pitch code",
          "[p25][imbe][conceal]")
{
    ImbeConcealment c;
    REQUIRE(c.update(VOICE.data(), CLEAN.data()) == Action::PLAY);

    SECTION("207 is the highest valid pitch code")
    {
        REQUIRE(c.update(withPitch(207).data(), CLEAN.data()) == Action::PLAY);
        REQUIRE(c.update(withPitch(0).data(), CLEAN.data()) == Action::PLAY);
    }

    SECTION("every code from 208 to 255 repeats, LSBs included")
    {
        for (unsigned int b0 = 208; b0 <= 255; b0++) {
            ImbeConcealment r;
            REQUIRE(r.update(VOICE.data(), CLEAN.data()) == Action::PLAY);
            const auto f = withPitch(static_cast<uint8_t>(b0));
            REQUIRE(r.update(f.data(), CLEAN.data()) == Action::REPEAT);
        }
    }
}

TEST_CASE("IMBE concealment repeat rule boundaries at e_R = 0",
          "[p25][imbe][conceal]")
{
    // With e_R near zero the rule is e_0 >= 2 and e_T >= 10 (plus the
    // small e_R this frame itself adds).
    struct {
        uint8_t e0;
        uint8_t total;
        Action action;
    } const cases[] = {
        { 1, 15, Action::PLAY },   // e_0 below 2: a clean u0 is kept.
        { 2, 10, Action::PLAY },   // e_T = 10 < 10 + 40 * 0.00365.
        { 2, 11, Action::REPEAT }, // 11 >= 10 + 40 * 0.004015.
        { 3, 11, Action::REPEAT }, // A corrupted u0 in a clean LDU.
        { 3, 3, Action::PLAY },    // e_0 alone does not repeat.
        { 0, 0, Action::PLAY },
    };

    for (const auto &t : cases) {
        ImbeConcealment c;
        REQUIRE(c.update(VOICE.data(), CLEAN.data()) == Action::PLAY);
        INFO("e0 " << int(t.e0) << " eT " << int(t.total));
        REQUIRE(c.update(VOICE.data(), errors(t.e0, t.total).data())
                == t.action);
    }
}

TEST_CASE("IMBE concealment repeat threshold rises with e_R",
          "[p25][imbe][conceal]")
{
    ImbeConcealment c;
    REQUIRE(c.update(VOICE.data(), CLEAN.data()) == Action::PLAY);

    // Six errors a frame outside u0 settle e_R near 6 * 0.000365 / 0.05 =
    // 0.0438, so the threshold climbs to 10 + 40 * 0.0438 = 11.75.
    for (int i = 0; i < 200; i++)
        REQUIRE(c.update(VOICE.data(), errors(0, 6).data()) == Action::PLAY);
    REQUIRE(std::fabs(rate(c) - 0.0438) < 0.001);

    SECTION("11 errors with e_0 = 2 now play")
    {
        REQUIRE(c.update(VOICE.data(), errors(2, 11).data()) == Action::PLAY);
    }

    SECTION("12 errors with e_0 = 2 still repeat")
    {
        REQUIRE(c.update(VOICE.data(), errors(2, 12).data()) == Action::REPEAT);
    }
}

TEST_CASE("IMBE concealment limits consecutive repeats", "[p25][imbe][conceal]")
{
    ImbeConcealment c;
    REQUIRE(c.update(VOICE.data(), CLEAN.data()) == Action::PLAY);

    for (uint8_t i = 1; i <= ImbeConcealment::MAX_REPEATS; i++) {
        REQUIRE(c.update(BAD_PITCH.data(), CLEAN.data()) == Action::REPEAT);
        REQUIRE(c.repeats() == i);
    }

    REQUIRE(c.update(BAD_PITCH.data(), CLEAN.data()) == Action::MUTE);
    REQUIRE(c.repeats() == ImbeConcealment::MAX_REPEATS + 1);

    // Once muted, the old frame is never repeated again.
    REQUIRE(c.update(BAD_PITCH.data(), CLEAN.data()) == Action::MUTE);

    // A good frame ends the run and may be repeated in turn.
    REQUIRE(c.update(VOICE.data(), CLEAN.data()) == Action::PLAY);
    REQUIRE(c.repeats() == 0);
    REQUIRE(c.update(BAD_PITCH.data(), CLEAN.data()) == Action::REPEAT);
}

TEST_CASE("IMBE concealment tracks the BABA-A error rate",
          "[p25][imbe][conceal]")
{
    ImbeConcealment c;

    // Compare the fixed-point rate with the floating-point recursion.
    double expected = 0.0;
    const uint8_t pattern[] = { 0, 4, 15, 9, 0, 0, 7, 12, 3, 1 };
    for (int i = 0; i < 300; i++) {
        const uint8_t total = pattern[i % 10];
        expected = (0.95 * expected) + (0.000365 * total);
        c.update(VOICE.data(), errors(0, total).data());
        REQUIRE(std::fabs(rate(c) - expected) < 0.0005);
    }

    // A clean channel brings the rate back to exactly zero.
    for (int i = 0; i < 400; i++)
        c.update(VOICE.data(), CLEAN.data());
    REQUIRE(c.errorRate() == 0);
}

TEST_CASE("IMBE concealment mutes above e_R = 0.0875", "[p25][imbe][conceal]")
{
    SECTION("eleven errors a frame sustained keep playing")
    {
        ImbeConcealment c;
        for (int i = 0; i < 500; i++)
            REQUIRE(c.update(VOICE.data(), errors(1, 11).data())
                    == Action::PLAY);
        REQUIRE(rate(c) < 0.0875);
    }

    SECTION("twelve errors a frame sustained mute, then recover")
    {
        ImbeConcealment c;
        int firstMute = -1;
        for (int i = 0; i < 500; i++) {
            const Action a = c.update(VOICE.data(), errors(1, 12).data());
            if ((a == Action::MUTE) && (firstMute < 0))
                firstMute = i;
            if (firstMute >= 0)
                REQUIRE(a == Action::MUTE);
        }
        REQUIRE(rate(c) > 0.0875);
        // The rate converges slowly: the mute comes after the time
        // constant of the recursion, not on the first bad frame.
        REQUIRE(firstMute > 20);

        // Sitting just above the limit, one clean frame brings e_R back
        // below it.
        REQUIRE(c.update(VOICE.data(), CLEAN.data()) == Action::PLAY);
        REQUIRE(rate(c) <= 0.0875);
    }

    SECTION("a mute holds while e_R stays high")
    {
        // Fifteen errors a frame settle e_R at 15 * 0.000365 / 0.05 =
        // 0.1095: clean frames take it to 0.104, 0.099, 0.094, 0.089 (all
        // muted) and 0.085 before audio returns.
        ImbeConcealment c;
        for (int i = 0; i < 200; i++)
            c.update(VOICE.data(), errors(0, 15).data());
        REQUIRE(std::fabs(rate(c) - 0.1095) < 0.001);
        int frames = 0;
        while (c.update(VOICE.data(), CLEAN.data()) == Action::MUTE)
            frames++;
        REQUIRE(frames == 4);
        REQUIRE(rate(c) <= 0.0875);
    }
}

TEST_CASE("IMBE concealment reset starts a new call", "[p25][imbe][conceal]")
{
    ImbeConcealment c;
    for (int i = 0; i < 40; i++)
        c.update(VOICE.data(), errors(0, 15).data());
    REQUIRE(c.errorRate() > 0);

    c.reset();
    REQUIRE(c.errorRate() == 0);
    REQUIRE(c.repeats() == 0);
    // Nothing from the previous call is repeated.
    REQUIRE(c.update(BAD_PITCH.data(), CLEAN.data()) == Action::MUTE);
}
