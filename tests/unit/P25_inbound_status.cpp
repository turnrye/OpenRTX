/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#include "protocols/P25/InboundStatus.hpp"
#include "protocols/P25/P25Defines.h"

using namespace P25;

/* Status symbols of an LDU: one every 72 bits after the first 70. */
static constexpr size_t LDU_SYMBOLS = 24;

/* Time between two LDUs on the air. */
static constexpr uint32_t LDU_MS = 180;

/**
 * Build an LDU whose status symbols all carry the same value, its other
 * bits set to ones, so that a misplaced read sees ones.
 *
 * @param unit: the unit.
 * @param value: the status symbol.
 */
static void makeLdu(uint8_t *unit, const InboundStatus::Symbol value)
{
    memset(unit, 0xFF, P25_LDU_FRAME_LENGTH_BYTES);
    InboundStatus::fill(unit, P25_LDU_FRAME_LENGTH_BITS, value);
}

TEST_CASE("P25 status symbols round trip in every slot", "[p25][status]")
{
    static constexpr InboundStatus::Symbol VALUES[] = {
        InboundStatus::UNKNOWN_TALKAROUND,
        InboundStatus::INBOUND_BUSY,
        InboundStatus::UNKNOWN_INBOUND,
        InboundStatus::INBOUND_IDLE,
    };

    uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES];
    for (const InboundStatus::Symbol value : VALUES) {
        makeLdu(unit, value);
        for (size_t i = 0; i < LDU_SYMBOLS; i++) {
            INFO("value " << int(value) << " symbol " << i);
            REQUIRE(InboundStatus::symbol(unit, i) == value);
        }
    }
}

TEST_CASE("P25 status symbols sit after every 70 bits, first bit high",
          "[p25][status]")
{
    // Busy is %01: the first bit sent is 0, the second 1 (TIA-102.BAAA-B
    // 7.4, table 16; MMDVMHost CP25Control::addBusyBits(data, len, false,
    // true) writes inbound busy the same way). The second symbol of a unit
    // is bits 142 and 143.
    uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES] = {};
    unit[143 / 8] |= 0x80 >> (143 % 8);
    CHECK(InboundStatus::symbol(unit, 0) == InboundStatus::UNKNOWN_TALKAROUND);
    CHECK(InboundStatus::symbol(unit, 1) == InboundStatus::INBOUND_BUSY);

    unit[142 / 8] |= 0x80 >> (142 % 8);
    CHECK(InboundStatus::symbol(unit, 1) == InboundStatus::INBOUND_IDLE);
}

TEST_CASE("P25 inbound channel busy state", "[p25][status]")
{
    InboundStatus inbound;
    uint8_t busy[P25_LDU_FRAME_LENGTH_BYTES];
    uint8_t idle[P25_LDU_FRAME_LENGTH_BYTES];
    uint8_t unknown[P25_LDU_FRAME_LENGTH_BYTES];
    uint8_t talkaround[P25_LDU_FRAME_LENGTH_BYTES];
    makeLdu(busy, InboundStatus::INBOUND_BUSY);
    makeLdu(idle, InboundStatus::INBOUND_IDLE);
    makeLdu(unknown, InboundStatus::UNKNOWN_INBOUND);
    makeLdu(talkaround, InboundStatus::UNKNOWN_TALKAROUND);

    const uint32_t t0 = 1000;

    SECTION("idle until a unit says busy")
    {
        CHECK_FALSE(inbound.busy(t0));
        inbound.update(unknown, P25_LDU_FRAME_LENGTH_BITS, t0);
        CHECK_FALSE(inbound.busy(t0));
        inbound.update(talkaround, P25_LDU_FRAME_LENGTH_BITS, t0);
        CHECK_FALSE(inbound.busy(t0));
        inbound.update(busy, P25_LDU_FRAME_LENGTH_BITS, t0);
        CHECK(inbound.busy(t0));
    }

    SECTION("an idle unit opens the channel at once")
    {
        inbound.update(busy, P25_LDU_FRAME_LENGTH_BITS, t0);
        inbound.update(idle, P25_LDU_FRAME_LENGTH_BITS, t0 + LDU_MS);
        CHECK_FALSE(inbound.busy(t0 + LDU_MS));
    }

    SECTION("busy survives two lost units, not three")
    {
        inbound.update(busy, P25_LDU_FRAME_LENGTH_BITS, t0);
        CHECK(inbound.busy(t0 + (2 * LDU_MS)));
        CHECK(inbound.busy(t0 + (3 * LDU_MS) - 1));
        CHECK_FALSE(inbound.busy(t0 + (3 * LDU_MS)));
    }

    SECTION("unknown units neither confirm nor clear busy")
    {
        inbound.update(busy, P25_LDU_FRAME_LENGTH_BITS, t0);
        inbound.update(unknown, P25_LDU_FRAME_LENGTH_BITS, t0 + LDU_MS);
        CHECK(inbound.busy(t0 + LDU_MS));
        inbound.update(unknown, P25_LDU_FRAME_LENGTH_BITS, t0 + (4 * LDU_MS));
        CHECK_FALSE(inbound.busy(t0 + (4 * LDU_MS)));
    }

    SECTION("busy units keep the channel busy")
    {
        for (uint32_t n = 0; n < 20; n++)
            inbound.update(busy, P25_LDU_FRAME_LENGTH_BITS, t0 + (n * LDU_MS));
        CHECK(inbound.busy(t0 + (20 * LDU_MS)));
    }

    SECTION("one corrupted symbol does not flip the state")
    {
        // Idle %11 with one bit error reads as busy %01
        uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES];
        memcpy(unit, idle, sizeof(unit));
        unit[P25_SS0_START / 8] &= ~(0x80 >> (P25_SS0_START % 8));
        REQUIRE(InboundStatus::symbol(unit, 0) == InboundStatus::INBOUND_BUSY);
        inbound.update(unit, P25_LDU_FRAME_LENGTH_BITS, t0);
        CHECK_FALSE(inbound.busy(t0));
    }

    SECTION("a repeater slotting its symbols still reads busy")
    {
        // Busy only at slot boundaries, unknown in between (TIA-102.BAAD-B
        // clause 3): one symbol in four
        uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES];
        makeLdu(unit, InboundStatus::UNKNOWN_INBOUND);
        for (size_t i = 0; i < LDU_SYMBOLS; i += 4) {
            const size_t bit = P25_SS0_START + (i * P25_SS_INCREMENT);
            unit[bit / 8] &= ~(0x80 >> (bit % 8));
            unit[(bit + 1) / 8] |= 0x80 >> ((bit + 1) % 8);
        }
        inbound.update(unit, P25_LDU_FRAME_LENGTH_BITS, t0);
        CHECK(inbound.busy(t0));
    }

    SECTION("short units count too")
    {
        uint8_t tdu[P25_TERM_FRAME_LENGTH_BYTES] = {};
        InboundStatus::fill(tdu, P25_TERM_FRAME_LENGTH_BITS,
                            InboundStatus::INBOUND_BUSY);
        inbound.update(tdu, P25_TERM_FRAME_LENGTH_BITS, t0);
        CHECK(inbound.busy(t0));
    }

    SECTION("the tick wrapping around does not stick busy")
    {
        const uint32_t late = UINT32_MAX - 100;
        inbound.update(busy, P25_LDU_FRAME_LENGTH_BITS, late);
        CHECK(inbound.busy(late + 200));
        CHECK_FALSE(inbound.busy(late + 1000));
    }

    SECTION("reset forgets a busy channel")
    {
        inbound.update(busy, P25_LDU_FRAME_LENGTH_BITS, t0);
        inbound.reset();
        CHECK_FALSE(inbound.busy(t0));
    }
}
