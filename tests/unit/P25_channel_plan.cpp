/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>

#include "protocols/P25/ChannelPlan.hpp"

using namespace P25;

/*
 * Synthetic identifiers: a UHF one on a 440 MHz base, a VHF one with a
 * negative offset, an 800 MHz style one and a TDMA one.
 */
static Tsbk::Identifier identifier(const uint8_t iden, const uint32_t base,
                                   const uint32_t spacing, const int32_t offset,
                                   const bool tdma)
{
    Tsbk::Identifier id = {};
    id.iden = iden;
    id.base = base;
    id.spacing = spacing;
    id.txOffset = offset;
    id.tdma = tdma;
    return id;
}

TEST_CASE("P25 channel plan computes FDMA frequencies exactly",
          "[p25][trunking]")
{
    ChannelPlan plan;
    plan.update(identifier(1, 440000000, 6250, 5000000, false));
    plan.update(identifier(2, 145000000, 12500, -600000, false));
    plan.update(identifier(3, 851006250, 6250, -45000000, false));
    REQUIRE(plan.count() == 3);

    freq_t rx = 0, tx = 0;
    REQUIRE(plan.frequency(0x1000, rx, tx) == 0);
    REQUIRE(rx == 440000000);
    REQUIRE(tx == 445000000);

    // Channel number 866: 440 MHz + 866 x 6.25 kHz
    REQUIRE(plan.frequency(0x1362, rx, tx) == 0);
    REQUIRE(rx == 445412500);
    REQUIRE(tx == 450412500);

    REQUIRE(plan.frequency(0x2FFF, rx, tx) == 0);
    REQUIRE(rx == 145000000 + (4095 * 12500));
    REQUIRE(tx == rx - 600000);

    REQUIRE(plan.frequency(0x3001, rx, tx) == 0);
    REQUIRE(rx == 851012500);
    REQUIRE(tx == 806012500);
}

TEST_CASE("P25 channel plan refuses unknown and TDMA identifiers",
          "[p25][trunking]")
{
    ChannelPlan plan;
    freq_t rx = 1, tx = 1;
    REQUIRE(plan.frequency(0x1000, rx, tx) == -ENOENT);
    REQUIRE(rx == 1);
    REQUIRE(plan.known(1) == false);

    plan.update(identifier(4, 440000000, 12500, 5000000, true));
    REQUIRE(plan.known(4));
    REQUIRE(plan.frequency(0x4010, rx, tx) == -ENOTSUP);

    // An identifier update turning it FDMA makes it followable
    plan.update(identifier(4, 440000000, 12500, 5000000, false));
    REQUIRE(plan.frequency(0x4010, rx, tx) == 0);
    REQUIRE(rx == 440200000);

    plan.reset();
    REQUIRE(plan.count() == 0);
    REQUIRE(plan.frequency(0x4010, rx, tx) == -ENOENT);
}

TEST_CASE("P25 channel plan refuses frequencies out of range",
          "[p25][trunking]")
{
    ChannelPlan plan;
    plan.update(identifier(5, 0xFFFFF000, 125000, 0, false));
    freq_t rx, tx;
    REQUIRE(plan.frequency(0x5FFF, rx, tx) == -ERANGE);

    plan.update(identifier(6, 1000, 6250, -2000000, false));
    REQUIRE(plan.frequency(0x6000, rx, tx) == -ERANGE);
}
