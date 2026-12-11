/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>

#include "protocols/DSTAR/Header.hpp"
#include "protocols/DSTAR/SlowDataDecoder.hpp"
#include "protocols/DSTAR/SlowDataEncoder.hpp"

using namespace DStar;

/* Frames of a superframe after its sync frame. */
static constexpr size_t DATA_FRAMES = SUPERFRAME_FRAMES - 1;

/**
 * Whiten a block of two frames as it goes on the air.
 */
static void whiten(const std::array<uint8_t, 6> &block, uint8_t *out)
{
    for (size_t i = 0; i < 6; i++)
        out[i] = block[i] ^ SLOW_DATA_SCRAMBLER[i % 3];
}

static Header makeHeader()
{
    Header h;
    h.setRpt2("DIRECT");
    h.setRpt1("DIRECT");
    h.setUr("CQCQCQ");
    h.setMy("N0CALL");
    h.setSuffix("TEST");
    h.updateCrc();
    return h;
}

TEST_CASE("D-STAR slow data whitening is the x^7+x^4+1 sequence", "[dstar]")
{
    /* Appendix 1: s[k] = s[k-7] ^ s[k-4], from all ones, sent least
     * significant bit first. */
    uint8_t reg = 0x7F;
    std::array<uint8_t, 3> bytes = {};

    for (size_t k = 0; k < 24; k++) {
        const uint8_t bit = ((reg >> 6) ^ (reg >> 3)) & 1u;
        reg = static_cast<uint8_t>(((reg << 1) | bit) & 0x7F);
        bytes[k / 8] |= static_cast<uint8_t>(bit << (k % 8));
    }

    REQUIRE(bytes == SLOW_DATA_SCRAMBLER);
}

TEST_CASE("D-STAR slow data encoder sends filler with nothing to send",
          "[dstar]")
{
    SlowDataEncoder enc;
    uint8_t out[DATA_SIZE];

    for (size_t i = 0; i < DATA_FRAMES; i++) {
        enc.next(out);
        for (size_t j = 0; j < DATA_SIZE; j++)
            REQUIRE((out[j] ^ SLOW_DATA_SCRAMBLER[j]) == SLOW_DATA_FILL_BYTE);
    }
}

TEST_CASE("D-STAR slow data message and header round trip", "[dstar]")
{
    SlowDataEncoder enc;
    SlowDataDecoder dec;
    const Header sent = makeHeader();

    enc.setMessage("Hello from OpenRTX!!");
    enc.setHeader(sent);

    bool gotText = false;
    bool gotHeader = false;
    for (size_t sf = 0; sf < 2; sf++) {
        dec.sync();
        for (size_t i = 0; i < DATA_FRAMES; i++) {
            uint8_t out[DATA_SIZE];
            enc.next(out);
            const SlowDataEvent ev = dec.push(out, true);
            gotText |= (ev == SlowDataEvent::TEXT);
            gotHeader |= (ev == SlowDataEvent::HEADER);
        }
        /* The message goes first, the header in the next superframe. */
        REQUIRE(gotText);
        REQUIRE(gotHeader == (sf == 1));
    }

    REQUIRE(strcmp(dec.message(), "Hello from OpenRTX!!") == 0);
    Header got;
    REQUIRE(dec.header(got));
    REQUIRE(memcmp(got.data(), sent.data(), HEADER_SIZE) == 0);
}

TEST_CASE("D-STAR slow data joined in the middle of a stream", "[dstar]")
{
    SlowDataEncoder enc;
    SlowDataDecoder dec;
    enc.setMessage("late");

    /* Miss the first five frames, then join at the next sync. */
    uint8_t out[DATA_SIZE];
    for (size_t i = 0; i < 5; i++)
        enc.next(out);
    for (size_t i = 5; i < DATA_FRAMES; i++) {
        enc.next(out);
        dec.push(out, true);
    }
    REQUIRE(dec.message()[0] == '\0');

    dec.sync();
    SlowDataEvent last = SlowDataEvent::NONE;
    for (size_t i = 0; i < DATA_FRAMES; i++) {
        enc.next(out);
        const SlowDataEvent ev = dec.push(out, true);
        if (ev != SlowDataEvent::NONE)
            last = ev;
    }

    REQUIRE(last == SlowDataEvent::TEXT);
    REQUIRE(strcmp(dec.message(), "late") == 0);
}

TEST_CASE("D-STAR slow data code squelch, fast data and simple data", "[dstar]")
{
    SlowDataDecoder dec;
    uint8_t air[6];

    whiten({ 0xC2, 0x19, 0x19, 0x66, 0x66, 0x66 }, air);
    REQUIRE(dec.push(air, true) == SlowDataEvent::NONE);
    REQUIRE(dec.push(air + 3, true) == SlowDataEvent::CODE_SQUELCH);
    REQUIRE(dec.codeSquelch() == 0x19);

    whiten({ 0x85, 1, 2, 3, 4, 5 }, air);
    dec.push(air, true);
    REQUIRE(dec.push(air + 3, true) == SlowDataEvent::FAST_DATA);

    whiten({ 0x9C, 1, 2, 3, 4, 5 }, air);
    dec.push(air, true);
    REQUIRE(dec.push(air + 3, true) == SlowDataEvent::FAST_DATA);

    whiten({ 0x35, '$', 'G', 'P', 'G', 'G' }, air);
    dec.push(air, true);
    REQUIRE(dec.push(air + 3, true) == SlowDataEvent::SIMPLE_DATA);

    whiten({ 0x66, 0x66, 0x66, 0x66, 0x66, 0x66 }, air);
    dec.push(air, true);
    REQUIRE(dec.push(air + 3, true) == SlowDataEvent::NONE);
}

TEST_CASE("D-STAR slow data takes only fast data from frames without voice",
          "[dstar]")
{
    SlowDataEncoder enc;
    SlowDataDecoder dec;
    enc.setMessage("Hello from OpenRTX!!");
    enc.setHeader(makeHeader());

    /* One frame in five without voice: no text and no header complete. */
    for (size_t sf = 0; sf < 2; sf++) {
        dec.sync();
        for (size_t i = 0; i < DATA_FRAMES; i++) {
            uint8_t out[DATA_SIZE];
            enc.next(out);
            REQUIRE(dec.push(out, (i % 5) != 4) == SlowDataEvent::NONE);
        }
    }

    REQUIRE(dec.message()[0] == '\0');
    Header got;
    REQUIRE(dec.header(got) == false);

    /* Fast data holds the voice field: its blocks are taken without. */
    uint8_t air[6];
    dec.sync();
    whiten({ 0x9C, 1, 2, 3, 4, 5 }, air);
    dec.push(air, false);
    REQUIRE(dec.push(air + 3, false) == SlowDataEvent::FAST_DATA);

    /* Past 28 bytes, a mini-header is no fast data. */
    whiten({ 0x9D, 1, 2, 3, 4, 5 }, air);
    dec.push(air, true);
    REQUIRE(dec.push(air + 3, true) == SlowDataEvent::NONE);
}

TEST_CASE("D-STAR slow data drops a header with a bad CRC", "[dstar]")
{
    SlowDataEncoder enc;
    SlowDataDecoder dec;
    Header h = makeHeader();
    h[30] ^= 0x01; /* the CRC no longer matches */
    enc.setHeader(h);

    dec.sync();
    for (size_t i = 0; i < DATA_FRAMES; i++) {
        uint8_t out[DATA_SIZE];
        enc.next(out);
        REQUIRE(dec.push(out, true) != SlowDataEvent::HEADER);
    }

    Header got;
    REQUIRE(dec.header(got) == false);
}
