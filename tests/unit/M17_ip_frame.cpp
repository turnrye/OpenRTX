/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>

#include "core/crc.h"
#include "protocols/M17/Callsign.hpp"
#include "protocols/M17/Datatypes.hpp"
#include "protocols/M17/IpFrame.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"

using namespace M17;

static constexpr size_t FRAME_SIZE = 54;

/*
 * Reference datagrams, built by hand from the layout of the IP framing and a
 * bitwise CRC written apart from the one under test.
 */

// Stream 0x1234, AB1CD to broadcast, voice stream, frame 1, payload 00..0F
static constexpr std::array<uint8_t, FRAME_SIZE> VOICE_FRAME = {
    0x4d, 0x31, 0x37, 0x20, 0x12, 0x34, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0x00, 0x00, 0x00, 0x9f, 0xdd, 0x51, 0x00, 0x05, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x91, 0xc9,
};

// Stream 0xBEEF, N0CALL to AB1CD, CAN 1, META A0..AD, last frame, number 2,
// payload F0..FF
static constexpr std::array<uint8_t, FRAME_SIZE> LAST_FRAME = {
    0x4d, 0x31, 0x37, 0x20, 0xbe, 0xef, 0x00, 0x00, 0x00, 0x9f, 0xdd,
    0x51, 0x00, 0x00, 0x4b, 0x13, 0xd1, 0x06, 0x00, 0x85, 0xa0, 0xa1,
    0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xac,
    0xad, 0x80, 0x02, 0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7,
    0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd, 0xfe, 0xff, 0xc7, 0xe1,
};

/**
 * Compare the content of a frame with a reference datagram.
 *
 * @param frame: frame to check.
 * @param expected: reference datagram.
 * @return true if the two are the same, byte by byte.
 */
static bool sameBytes(const IpFrame &frame,
                      const std::array<uint8_t, FRAME_SIZE> &expected)
{
    return std::equal(expected.begin(), expected.end(), frame.data());
}

TEST_CASE("CRC of the M17 specification test vectors", "[m17][ip][crc]")
{
    // "CRC Test Vectors" table of the M17 specification
    std::array<uint8_t, 256> ramp;
    for (size_t i = 0; i < ramp.size(); i++)
        ramp[i] = i;

    REQUIRE(crc_m17("", 0) == 0xFFFF);
    REQUIRE(crc_m17("A", 1) == 0x206E);
    REQUIRE(crc_m17("123456789", 9) == 0x772B);
    REQUIRE(crc_m17(ramp.data(), ramp.size()) == 0x1C31);
}

TEST_CASE("IP frame size is the one of a reflector datagram", "[m17][ip]")
{
    size_t size = IpFrame::SIZE;
    REQUIRE(size == FRAME_SIZE);
}

TEST_CASE("Encode a voice IP frame", "[m17][ip]")
{
    LinkSetupFrame lsf;
    lsf.setSource(Callsign("AB1CD"));

    streamType_t type;
    type.value = 0;
    type.fields.dataMode = DATAMODE_STREAM;
    type.fields.dataType = DATATYPE_VOICE;
    lsf.setType(type);

    payload_t payload;
    for (size_t i = 0; i < payload.size(); i++)
        payload[i] = i;

    IpFrame frame;
    frame.setStreamId(0x1234);
    frame.setLsf(lsf);
    frame.setFrameNumber(1);
    frame.setPayload(payload);
    frame.updateCrc();

    REQUIRE(sameBytes(frame, VOICE_FRAME));
}

TEST_CASE("Encode the last IP frame of a stream", "[m17][ip]")
{
    LinkSetupFrame lsf;
    lsf.setSource(Callsign("N0CALL"));
    lsf.setDestination(Callsign("AB1CD"));

    streamType_t type;
    type.value = 0;
    type.fields.dataMode = DATAMODE_STREAM;
    type.fields.dataType = DATATYPE_VOICE;
    type.fields.CAN = 1;
    lsf.setType(type);

    for (size_t i = 0; i < sizeof(meta_t); i++)
        lsf.metadata().raw_data[i] = 0xA0 + i;

    payload_t payload;
    for (size_t i = 0; i < payload.size(); i++)
        payload[i] = 0xF0 + i;

    IpFrame frame;
    frame.setStreamId(0xBEEF);
    frame.setLsf(lsf);
    frame.lastFrame();
    frame.setFrameNumber(2);
    frame.setPayload(payload);
    frame.updateCrc();

    REQUIRE(sameBytes(frame, LAST_FRAME));
}

TEST_CASE("Decode a voice IP frame", "[m17][ip]")
{
    IpFrame frame;
    REQUIRE(frame.load(VOICE_FRAME.data(), VOICE_FRAME.size()));

    REQUIRE(frame.getStreamId() == 0x1234);
    REQUIRE(frame.getFrameNumber() == 1);
    REQUIRE_FALSE(frame.isLastFrame());

    LinkSetupFrame lsf = frame.getLsf();
    REQUIRE(lsf.valid());
    REQUIRE(lsf.getSource() == Callsign("AB1CD"));
    REQUIRE(lsf.getDestination().isSpecial());
    REQUIRE(lsf.getType().fields.dataMode == DATAMODE_STREAM);
    REQUIRE(lsf.getType().fields.dataType == DATATYPE_VOICE);
    REQUIRE(lsf.getType().fields.CAN == 0);

    // CRC of the 28 bytes of link setup data, from the same bitwise CRC
    REQUIRE(lsf.getData()[28] == 0xe9);
    REQUIRE(lsf.getData()[29] == 0x32);

    for (size_t i = 0; i < 16; i++)
        REQUIRE(frame.getPayload()[i] == i);
}

TEST_CASE("Decode the last IP frame of a stream", "[m17][ip]")
{
    IpFrame frame;
    REQUIRE(frame.load(LAST_FRAME.data(), LAST_FRAME.size()));

    REQUIRE(frame.getStreamId() == 0xBEEF);
    REQUIRE(frame.getFrameNumber() == 2);
    REQUIRE(frame.isLastFrame());

    LinkSetupFrame lsf = frame.getLsf();
    REQUIRE(lsf.valid());
    REQUIRE(lsf.getSource() == Callsign("N0CALL"));
    REQUIRE(lsf.getDestination() == Callsign("AB1CD"));
    REQUIRE(lsf.getType().fields.CAN == 1);
    REQUIRE(lsf.metadata().raw_data[0] == 0xA0);
    REQUIRE(lsf.metadata().raw_data[13] == 0xAD);
    REQUIRE(frame.getPayload()[15] == 0xFF);
}

TEST_CASE("IP frame round trip", "[m17][ip]")
{
    IpFrame decoded;
    REQUIRE(decoded.load(LAST_FRAME.data(), LAST_FRAME.size()));

    LinkSetupFrame lsf = decoded.getLsf();
    payload_t payload;
    std::copy(decoded.getPayload(), decoded.getPayload() + payload.size(),
              payload.begin());

    IpFrame encoded;
    encoded.setStreamId(decoded.getStreamId());
    encoded.setLsf(lsf);
    encoded.setFrameNumber(decoded.getFrameNumber());
    encoded.lastFrame();
    encoded.setPayload(payload);
    encoded.updateCrc();

    REQUIRE(sameBytes(encoded, LAST_FRAME));
}

TEST_CASE("IP frame rejects malformed datagrams", "[m17][ip]")
{
    IpFrame frame;
    REQUIRE(frame.load(VOICE_FRAME.data(), VOICE_FRAME.size()));

    SECTION("Wrong CRC")
    {
        auto bad = LAST_FRAME;
        bad[40] ^= 0x01;
        REQUIRE_FALSE(frame.load(bad.data(), bad.size()));
    }

    SECTION("Wrong magic number")
    {
        // A packet mode datagram, "M17P", with a CRC that matches
        auto bad = LAST_FRAME;
        bad[3] = 'P';
        uint16_t crc = crc_m17(bad.data(), FRAME_SIZE - 2);
        bad[FRAME_SIZE - 2] = crc >> 8;
        bad[FRAME_SIZE - 1] = crc & 0xFF;
        REQUIRE_FALSE(frame.load(bad.data(), bad.size()));
    }

    SECTION("Wrong length")
    {
        std::array<uint8_t, FRAME_SIZE + 1> longer = {};
        std::copy(LAST_FRAME.begin(), LAST_FRAME.end(), longer.begin());
        REQUIRE_FALSE(frame.load(longer.data(), longer.size()));
        REQUIRE_FALSE(frame.load(LAST_FRAME.data(), FRAME_SIZE - 1));
        REQUIRE_FALSE(frame.load(LAST_FRAME.data(), 0));
    }

    // A rejected datagram leaves the frame as it was
    REQUIRE(sameBytes(frame, VOICE_FRAME));
}
