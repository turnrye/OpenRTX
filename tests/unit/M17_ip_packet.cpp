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

#include "protocols/M17/Callsign.hpp"
#include "protocols/M17/Datatypes.hpp"
#include "protocols/M17/IpPacket.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"
#include "protocols/M17/SmsPacket.hpp"

using namespace M17;

/*
 * Reference datagram, built by hand from the layout mrefd gives to its packets
 * and a bitwise CRC written apart from the one under test: the text message
 * "Hi" from N0CALL to AB1CD, on channel access number 1.
 */
static constexpr std::array<uint8_t, 40> SMS_PACKET = {
    0x4d, 0x31, 0x37, 0x50, 0x00, 0x00, 0x00, 0x9f, 0xdd, 0x51,
    0x00, 0x00, 0x4b, 0x13, 0xd1, 0x06, 0x00, 0x82, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0xe2, 0x98, 0x05, 0x48, 0x69, 0x00, 0x8a, 0x16,
};

// Offsets of the two CRCs and of the TYPE field in the datagram above
static constexpr size_t LSF_CRC_OFFSET = 32;
static constexpr size_t DATA_CRC_OFFSET = 38;
static constexpr size_t TYPE_LSB_OFFSET = 17;

/**
 * Build the Link Setup Frame of the reference datagram.
 *
 * @return the Link Setup Frame of a packet from N0CALL to AB1CD.
 */
static LinkSetupFrame makeLsf()
{
    LinkSetupFrame lsf;
    lsf.setSource(Callsign("N0CALL"));
    lsf.setDestination(Callsign("AB1CD"));

    streamType_t type;
    type.value = 0;
    type.fields.dataMode = DATAMODE_PACKET;
    type.fields.dataType = DATATYPE_DATA;
    type.fields.CAN = 1;
    lsf.setType(type);

    return lsf;
}

TEST_CASE("Encode a text message as an IP packet", "[m17][ip][packet]")
{
    std::array<uint8_t, 16> data;
    size_t len = smsPacket_format("Hi", 2, data.data(), data.size());
    REQUIRE(len == 4);

    LinkSetupFrame lsf = makeLsf();
    IpPacket packet;
    packet.setLsf(lsf);
    REQUIRE(packet.setPayload(data.data(), len));

    REQUIRE(packet.size() == SMS_PACKET.size());
    REQUIRE(std::equal(SMS_PACKET.begin(), SMS_PACKET.end(), packet.data()));
}

TEST_CASE("Decode a text message from an IP packet", "[m17][ip][packet]")
{
    IpPacket packet;
    REQUIRE(packet.load(SMS_PACKET.data(), SMS_PACKET.size()));
    REQUIRE(packet.size() == SMS_PACKET.size());

    LinkSetupFrame lsf = packet.getLsf();
    REQUIRE(lsf.valid());
    REQUIRE(lsf.getSource() == Callsign("N0CALL"));
    REQUIRE(lsf.getDestination() == Callsign("AB1CD"));
    REQUIRE(lsf.getType().fields.dataMode == DATAMODE_PACKET);
    REQUIRE(lsf.getType().fields.CAN == 1);

    size_t textLen = 0;
    REQUIRE(packet.payloadSize() == 4);
    const char *text = smsPacket_getText(packet.getPayload(),
                                         packet.payloadSize(), &textLen);
    REQUIRE(text != nullptr);
    REQUIRE(textLen == 2);
    REQUIRE(memcmp(text, "Hi", 2) == 0);
}

TEST_CASE("IP packet rejects what is not a packet", "[m17][ip][packet]")
{
    std::array<uint8_t, SMS_PACKET.size()> bad = SMS_PACKET;
    IpPacket packet;

    SECTION("Wrong magic number")
    {
        bad[3] = ' ';
    }

    SECTION("Corrupted Link Setup Frame")
    {
        bad[LSF_CRC_OFFSET] ^= 0x01;
    }

    SECTION("Corrupted data")
    {
        bad[DATA_CRC_OFFSET - 1] ^= 0x01;
    }

    SECTION("Stream mode in the TYPE field")
    {
        // With the two CRCs right, so that only the mode is wrong
        LinkSetupFrame lsf = makeLsf();
        streamType_t type = lsf.getType();
        type.fields.dataMode = DATAMODE_STREAM;
        lsf.setType(type);
        lsf.updateCrc();
        std::copy(lsf.getData(), lsf.getData() + 30, bad.begin() + 4);
        REQUIRE((bad[TYPE_LSB_OFFSET] & 0x01) == 0x01);
    }

    REQUIRE_FALSE(packet.load(bad.data(), bad.size()));
    REQUIRE(packet.payloadSize() == 0);
}

TEST_CASE("IP packet rejects a wrong length", "[m17][ip][packet]")
{
    IpPacket packet;

    // One byte short of its CRC, and what mrefd takes as a control packet
    REQUIRE_FALSE(packet.load(SMS_PACKET.data(), SMS_PACKET.size() - 1));
    REQUIRE_FALSE(packet.load(SMS_PACKET.data(), 37));
    REQUIRE_FALSE(packet.load(SMS_PACKET.data(), 0));

    std::array<uint8_t, IpPacket::MAX_SIZE + 1> large = {};
    std::copy(SMS_PACKET.begin(), SMS_PACKET.end(), large.begin());
    REQUIRE_FALSE(packet.load(large.data(), large.size()));
}

TEST_CASE("IP packet bounds the length of its data", "[m17][ip][packet]")
{
    std::array<uint8_t, IpPacket::MAX_PAYLOAD + 1> data;
    for (size_t i = 0; i < data.size(); i++)
        data[i] = i;

    LinkSetupFrame lsf = makeLsf();
    IpPacket packet;
    packet.setLsf(lsf);

    REQUIRE_FALSE(packet.setPayload(data.data(), 0));
    REQUIRE_FALSE(packet.setPayload(data.data(), IpPacket::MIN_PAYLOAD - 1));
    REQUIRE_FALSE(packet.setPayload(data.data(), IpPacket::MAX_PAYLOAD + 1));
    REQUIRE(packet.payloadSize() == 0);

    // The longest packet is as long as the longest datagram mrefd forwards
    REQUIRE(packet.setPayload(data.data(), IpPacket::MAX_PAYLOAD));
    REQUIRE(packet.size() == 859);

    IpPacket decoded;
    REQUIRE(decoded.load(packet.data(), packet.size()));
    REQUIRE(decoded.payloadSize() == IpPacket::MAX_PAYLOAD);
    REQUIRE(std::equal(data.begin(), data.end() - 1, decoded.getPayload()));
    REQUIRE(decoded.getLsf().getSource() == Callsign("N0CALL"));
}
