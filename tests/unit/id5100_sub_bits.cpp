/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>

#include "platform/targets/ID5100_main/sub_bits.hpp"

// The SUB's SCI3_2 sending one byte in clocked synchronous mode with the
// external clock (HM 21.4.3), as the main's port sees it. Time is counted
// in port accesses: each access is one tick, half a bit is `halfTicks`. A
// bit goes out `dataDelay` ticks after a falling edge. With no next byte
// (Icom's loader, 0x1198, and any byte sent alone) TEND comes as bit 7
// starts and the sender drops TE `teOff` ticks later: TXD is back high.
// A DTC-fed sender (the application's hello) keeps TE on.
namespace
{

struct SubTx {
    uint8_t byte;
    int dataDelay = 1;
    int teOff = 3;
    int halfTicks = 8;
    bool keepsTe = false;

    long t = 0;
    bool sck = true;
    int bits = 0;
    bool level = true; // TXD before the first bit: idle high
    bool next = true;
    long nextAt = 0;
    long teOffAt = -1;

    void edge(bool high)
    {
        t++;
        if (sck && !high && (bits < 8)) {
            next = ((byte >> bits) & 1) != 0;
            nextAt = t + dataDelay;
            bits++;
            if ((bits == 8) && !keepsTe)
                teOffAt = t + teOff;
        }
        sck = high;
    }

    bool txd()
    {
        t++;
        if ((teOffAt >= 0) && (t >= teOffAt))
            return true;
        if (t >= nextAt)
            level = next;
        return level;
    }
};

struct Port {
    SubTx &sub;
    void sck(bool high)
    {
        sub.edge(high);
    }
    bool rxd()
    {
        return sub.txd();
    }
    void half()
    {
        sub.t += sub.halfTicks;
    }
};

uint8_t readEarly(SubTx sub, int sampleReads = 1)
{
    Port port{ sub };
    return id5100::subReadByte(port, sampleReads);
}

/** The first build's reader: the bit read after the rising edge. */
uint8_t readAfterRise(SubTx sub)
{
    Port port{ sub };
    uint8_t b = 0;
    for (int i = 0; i < 8; i++) {
        port.sck(false);
        port.half();
        port.sck(true);
        port.half();
        b = static_cast<uint8_t>((b >> 1) | (port.rxd() ? 0x80 : 0));
    }
    return b;
}

SubTx loader(uint8_t b)
{
    SubTx s;
    s.byte = b;
    return s;
}

} // namespace

TEST_CASE("A byte the loader sends alone reads right", "[sub_bits]")
{
    for (int v = 0; v < 256; v++)
        REQUIRE(readEarly(loader(static_cast<uint8_t>(v))) == v);
    std::string error;
    for (char c : std::string("ERROR"))
        error += static_cast<char>(readEarly(loader(static_cast<uint8_t>(c))));
    CHECK(error == "ERROR");
}

TEST_CASE("Read after the rising edge, bit 7 is the idle level", "[sub_bits]")
{
    // The bench, 2026-12-18: 55 read as D5, "ERROR" as C5 D2 D2 CF D2
    CHECK(readAfterRise(loader(0x55)) == 0xD5);
    CHECK(readAfterRise(loader('E')) == 0xC5);
    CHECK(readAfterRise(loader('R')) == 0xD2);
    CHECK(readAfterRise(loader('O')) == 0xCF);
}

TEST_CASE("A sender that keeps TE on reads right either way", "[sub_bits]")
{
    for (int v : { 0x00, 0x55, 0x7F, 0xFC, 0xFE }) {
        SubTx s = loader(static_cast<uint8_t>(v));
        s.keepsTe = true;
        CHECK(readEarly(s) == v);
        CHECK(readAfterRise(s) == v);
    }
}

TEST_CASE("The bit is read after the SUB put it out, before TE drops",
          "[sub_bits]")
{
    SubTx slow = loader(0x55);
    slow.dataDelay = 2;
    CHECK(readEarly(slow, 0) != 0x55);         // too early: the bit before
    CHECK(readEarly(slow, 1) == 0x55);
    CHECK(readEarly(loader(0x55), 3) == 0xD5); // too late: TE dropped
    for (int pace : { 1, 8, 64, 4096 }) {
        SubTx s = loader(0xA6);
        s.halfTicks = pace;
        CHECK(readEarly(s) == 0xA6); // whatever the link's pace
    }
}
