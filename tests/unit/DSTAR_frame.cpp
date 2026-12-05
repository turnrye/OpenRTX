/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>

#include "protocols/DSTAR/FrameDecoder.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/DSTAR/Header.hpp"

using namespace DStar;

/*
 * Lieven AI5US's golden vector (tests/unit/dstar_protocol.cpp on his dstar
 * branch): the header below after FEC, interleaving and scrambling, as
 * MMDVM's CDStarTX::txHeader() produces it once its output is shifted by
 * the 4 frame sync bits it carries in its first byte. Its CRC is 0xBF55.
 */
static constexpr codedHeader_t GOLDEN_FEC = {
    0x38, 0xCD, 0xC3, 0x4D, 0x40, 0xFC, 0x38, 0xA8, 0xA0, 0x7C, 0xA1, 0x1C,
    0xFB, 0xA2, 0xB1, 0x5E, 0x07, 0x66, 0x1B, 0xF6, 0x81, 0x06, 0xD9, 0x36,
    0x92, 0xAB, 0x32, 0x82, 0x13, 0xCC, 0x0B, 0xF4, 0x5F, 0x83, 0x1C, 0x58,
    0x2A, 0x94, 0x95, 0xD8, 0xC3, 0xFF, 0xF7, 0xA0, 0x4B, 0xC1, 0xEA, 0xF8,
    0xF3, 0x96, 0x67, 0xF5, 0x1D, 0x8E, 0xCC, 0xE7, 0x9D, 0x6F, 0xAC, 0x2E,
    0xD0, 0xBF, 0x52, 0xAB, 0xBE, 0x32, 0x2B, 0x07, 0x95, 0x53, 0xC9, 0x05,
    0xD6, 0x6A, 0x24, 0xE0, 0x4A, 0x77, 0x1F, 0xAE, 0x49, 0xA6, 0x00,
};

/* Frames of a superframe after its sync frame. */
static constexpr size_t DATA_FRAMES = SUPERFRAME_FRAMES - 1;

static Header goldenHeader()
{
    Header h;
    h.setRpt2("DIRECT");
    h.setRpt1("DIRECT");
    h.setUr("CQCQCQ");
    h.setMy("DL1ABC");
    h.setSuffix("ID51");
    h.updateCrc();
    return h;
}

/**
 * Turn a coded header into soft bits at full confidence.
 */
static softHeader_t toSoft(const codedHeader_t &coded)
{
    softHeader_t soft;

    for (size_t i = 0; i < HEADER_CODED_BITS; i++)
        soft[i] = ((coded[i / 8] >> (i % 8)) & 1u) ? 255 : 0;

    return soft;
}

static uint32_t nextRandom(uint32_t &seed)
{
    seed = (seed * 1103515245u) + 12345u;
    return seed >> 16;
}

TEST_CASE("D-STAR header FEC matches MMDVM's encoding", "[dstar]")
{
    const Header h = goldenHeader();
    REQUIRE(h[39] == 0x55);
    REQUIRE(h[40] == 0xBF);

    FrameEncoder enc;
    codedHeader_t coded;
    enc.encodeHeader(h, coded);

    REQUIRE(coded == GOLDEN_FEC);
}

TEST_CASE("D-STAR header FEC decodes the golden vector", "[dstar]")
{
    FrameDecoder dec;
    Header h;

    REQUIRE(dec.decodeHeader(toSoft(GOLDEN_FEC), h) == 0);
    REQUIRE(memcmp(h.data(), goldenHeader().data(), HEADER_SIZE) == 0);
}

TEST_CASE("D-STAR header FEC corrects spread bit errors", "[dstar]")
{
    FrameEncoder enc;
    FrameDecoder dec;
    codedHeader_t coded;
    enc.encodeHeader(goldenHeader(), coded);

    for (size_t errors = 1; errors <= 12; errors++) {
        softHeader_t soft = toSoft(coded);
        uint32_t seed = static_cast<uint32_t>(errors);

        /* One error in each of 'errors' slices of the header. */
        const size_t slice = HEADER_CODED_BITS / errors;
        for (size_t e = 0; e < errors; e++) {
            const size_t bit = (e * slice) + (nextRandom(seed) % slice);
            soft[bit] = 255 - soft[bit];
        }

        Header h;
        REQUIRE(dec.decodeHeader(soft, h) == static_cast<int>(errors));
        REQUIRE(memcmp(h.data(), goldenHeader().data(), HEADER_SIZE) == 0);
    }
}

TEST_CASE("D-STAR header FEC rejects a wrecked header", "[dstar]")
{
    FrameDecoder dec;
    softHeader_t soft = toSoft(GOLDEN_FEC);

    for (size_t i = 100; i < 200; i++)
        soft[i] = 255 - soft[i];

    Header h;
    REQUIRE(dec.decodeHeader(soft, h) < 0);
}

TEST_CASE("D-STAR frames carry the data sync every 21 frames", "[dstar]")
{
    FrameEncoder enc;
    codedHeader_t coded;
    enc.encodeHeader(goldenHeader(), coded);

    for (size_t i = 0; i < (3 * SUPERFRAME_FRAMES); i++) {
        frame_t f;
        enc.encodeFrame(SILENCE.data(), f);

        REQUIRE(memcmp(f.data(), SILENCE.data(), VOICE_SIZE) == 0);
        const bool sync = memcmp(&f[VOICE_SIZE], DATA_SYNC.data(), DATA_SIZE)
                       == 0;
        REQUIRE(sync == ((i % SUPERFRAME_FRAMES) == 0));
    }
}

TEST_CASE("D-STAR frames round trip the message and the header", "[dstar]")
{
    FrameEncoder enc;
    FrameDecoder dec;
    codedHeader_t coded;
    const Header sent = goldenHeader();

    enc.setMessage("OpenRTX D-STAR test");
    enc.encodeHeader(sent, coded);

    bool text = false;
    bool header = false;
    for (size_t i = 0; i < (2 * SUPERFRAME_FRAMES); i++) {
        frame_t f;
        enc.encodeFrame(SILENCE.data(), f);

        /* A data sync with two bits wrong still counts. */
        if (i == SUPERFRAME_FRAMES)
            f[VOICE_SIZE] ^= 0x11;

        const SlowDataEvent ev = dec.decodeFrame(f);
        REQUIRE(dec.syncFrame() == ((i % SUPERFRAME_FRAMES) == 0));
        text |= (ev == SlowDataEvent::TEXT);
        header |= (ev == SlowDataEvent::HEADER);
    }

    REQUIRE(text);
    REQUIRE(header);
    REQUIRE(strcmp(dec.slowData().message(), "OpenRTX D-STAR test") == 0);
    REQUIRE(dec.fastData() == false);

    Header got;
    REQUIRE(dec.slowData().header(got));
    REQUIRE(memcmp(got.data(), sent.data(), HEADER_SIZE) == 0);
}

TEST_CASE("D-STAR frames joined late wait for the data sync", "[dstar]")
{
    FrameEncoder enc;
    FrameDecoder dec;
    codedHeader_t coded;

    enc.setMessage("late entry");
    enc.encodeHeader(goldenHeader(), coded);

    frame_t f;
    for (size_t i = 0; i < 8; i++)
        enc.encodeFrame(SILENCE.data(), f);

    /* Frames 8 to 20 come before any sync: nothing decodes. */
    for (size_t i = 8; i < SUPERFRAME_FRAMES; i++) {
        enc.encodeFrame(SILENCE.data(), f);
        REQUIRE(dec.decodeFrame(f) == SlowDataEvent::NONE);
    }

    /* The header resend fills this superframe, the message the next. */
    bool text = false;
    for (size_t i = 0; i < (2 * SUPERFRAME_FRAMES); i++) {
        enc.encodeFrame(SILENCE.data(), f);
        text |= (dec.decodeFrame(f) == SlowDataEvent::TEXT);
    }

    REQUIRE(text);
    REQUIRE(strcmp(dec.slowData().message(), "late entry") == 0);
}

TEST_CASE("D-STAR fast data blocks mark the frames", "[dstar]")
{
    FrameDecoder dec;
    frame_t f;

    memcpy(f.data(), SILENCE.data(), VOICE_SIZE);
    memcpy(&f[VOICE_SIZE], DATA_SYNC.data(), DATA_SIZE);
    dec.decodeFrame(f);

    /* A fast data block: mini-header 0x8A. */
    const uint8_t block[6] = { 0x8A, 1, 2, 3, 4, 5 };
    for (size_t half = 0; half < 2; half++) {
        for (size_t i = 0; i < DATA_SIZE; i++)
            f[VOICE_SIZE + i] = block[(half * DATA_SIZE) + i]
                              ^ SLOW_DATA_SCRAMBLER[i];
        dec.decodeFrame(f);
    }
    REQUIRE(dec.fastData());

    /* Two superframes without fast data clear it. */
    for (size_t sf = 0; sf < 2; sf++) {
        memcpy(&f[VOICE_SIZE], DATA_SYNC.data(), DATA_SIZE);
        dec.decodeFrame(f);
        for (size_t i = 0; i < DATA_FRAMES; i++) {
            for (size_t j = 0; j < DATA_SIZE; j++)
                f[VOICE_SIZE + j] = SLOW_DATA_FILL_BYTE
                                  ^ SLOW_DATA_SCRAMBLER[j];
            dec.decodeFrame(f);
        }
    }
    REQUIRE(dec.fastData() == false);
}
