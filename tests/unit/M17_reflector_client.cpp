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
#include "protocols/M17/IpFrame.hpp"
#include "protocols/M17/LinkSetupFrame.hpp"
#include "protocols/M17/ReflectorClient.hpp"

using namespace M17;

using packet_t = ReflectorClient::packet_t;

static constexpr int64_t T0 = 100000;
static constexpr int64_t CONNECT_RETRY_MS = ReflectorClient::CONNECT_RETRY_MS;
static constexpr int64_t REFUSED_RETRY_MS = ReflectorClient::REFUSED_RETRY_MS;
static constexpr int64_t KEEPALIVE_TIMEOUT_MS =
    ReflectorClient::KEEPALIVE_TIMEOUT_MS;
static constexpr int64_t STREAM_MAX_MS = ReflectorClient::STREAM_MAX_MS;

// "CONN", N0CALL, module C
static constexpr std::array<uint8_t, 11> CONN_PACKET = {
    0x43, 0x4f, 0x4e, 0x4e, 0x00, 0x00, 0x4b, 0x13, 0xd1, 0x06, 0x43,
};

// "PONG", N0CALL
static constexpr std::array<uint8_t, 10> PONG_PACKET = {
    0x50, 0x4f, 0x4e, 0x47, 0x00, 0x00, 0x4b, 0x13, 0xd1, 0x06,
};

// "DISC", N0CALL
static constexpr std::array<uint8_t, 10> DISC_PACKET = {
    0x44, 0x49, 0x53, 0x43, 0x00, 0x00, 0x4b, 0x13, 0xd1, 0x06,
};

// "PING", M17-M17
static constexpr std::array<uint8_t, 10> PING_PACKET = {
    0x50, 0x49, 0x4e, 0x47, 0x00, 0x21, 0x19, 0xce, 0xca, 0xed,
};

static constexpr std::array<uint8_t, 4> ACKN_PACKET = { 'A', 'C', 'K', 'N' };
static constexpr std::array<uint8_t, 4> NACK_PACKET = { 'N', 'A', 'C', 'K' };

// Stream 0x1234, AB1CD to broadcast, voice stream, frame 1, payload 00..0F:
// the reference datagram of the IP frame tests
static constexpr std::array<uint8_t, 54> VOICE_FRAME = {
    0x4d, 0x31, 0x37, 0x20, 0x12, 0x34, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xff, 0x00, 0x00, 0x00, 0x9f, 0xdd, 0x51, 0x00, 0x05, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x01, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
    0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x91, 0xc9,
};

// Text message "Hi" from N0CALL to AB1CD, channel access number 1: the
// reference datagram of the IP packet tests
static constexpr std::array<uint8_t, 40> SMS_PACKET = {
    0x4d, 0x31, 0x37, 0x50, 0x00, 0x00, 0x00, 0x9f, 0xdd, 0x51,
    0x00, 0x00, 0x4b, 0x13, 0xd1, 0x06, 0x00, 0x82, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0xe2, 0x98, 0x05, 0x48, 0x69, 0x00, 0x8a, 0x16,
};

/**
 * Check that a datagram handed out by the client is the expected one.
 *
 * @param packet: buffer filled by the client.
 * @param len: length returned by the client.
 * @param expected: reference datagram.
 * @return true if length and content match.
 */
template <size_t N>
static bool isPacket(const packet_t &packet, const size_t len,
                     const std::array<uint8_t, N> &expected)
{
    return (len == N)
        && std::equal(expected.begin(), expected.end(), packet.begin());
}

/**
 * Pass the client a datagram.
 *
 * @param client: client under test.
 * @param packet: datagram coming from the reflector.
 * @param now: current time, in milliseconds.
 * @return true if the client hands out a stream frame.
 */
template <size_t N>
static bool feed(ReflectorClient &client, const std::array<uint8_t, N> &packet,
                 const int64_t now)
{
    ReflectorRx rx = client.receive(packet.data(), packet.size(), now);
    return rx == ReflectorRx::STREAM;
}

/**
 * Pass the client a stream frame coming from the reflector.
 *
 * @param client: client under test.
 * @param streamId: identifier of the stream.
 * @param frameNum: frame sequence number.
 * @param isLast: true to set the end of stream flag.
 * @param now: current time, in milliseconds.
 * @return true if the client hands out a stream frame.
 */
static bool feedStream(ReflectorClient &client, const uint16_t streamId,
                       const uint16_t frameNum, const bool isLast,
                       const int64_t now)
{
    LinkSetupFrame lsf;
    lsf.setSource(Callsign("AB1CD"));

    payload_t payload;
    payload.fill(frameNum & 0xFF);

    IpFrame frame;
    frame.setStreamId(streamId);
    frame.setLsf(lsf);
    frame.setFrameNumber(frameNum);
    frame.setPayload(payload);
    if (isLast)
        frame.lastFrame();

    frame.updateCrc();

    ReflectorRx rx = client.receive(frame.data(), IpFrame::SIZE, now);
    return rx == ReflectorRx::STREAM;
}

/**
 * Bring a client to the connected state.
 *
 * @param client: client under test.
 * @param now: current time, in milliseconds.
 */
static void link(ReflectorClient &client, const int64_t now)
{
    packet_t packet;

    client.connect(Callsign("N0CALL"), 'C', now);
    client.update(now, packet);
    feed(client, ACKN_PACKET, now);
}

TEST_CASE("Reflector client links to a module", "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;

    // Nothing is sent before a link is requested
    REQUIRE(client.getState() == ReflectorState::IDLE);
    REQUIRE(client.update(T0, packet) == 0);

    client.connect(Callsign("N0CALL"), 'C', T0);
    REQUIRE(client.getState() == ReflectorState::CONNECTING);

    // The request goes out at once, and only once
    size_t len = client.update(T0, packet);
    REQUIRE(isPacket(packet, len, CONN_PACKET));
    REQUIRE(client.update(T0 + 1, packet) == 0);

    REQUIRE_FALSE(feed(client, ACKN_PACKET, T0 + 20));
    REQUIRE(client.getState() == ReflectorState::CONNECTED);
    REQUIRE(client.update(T0 + 21, packet) == 0);
}

TEST_CASE("Reflector client repeats an unanswered link request",
          "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;

    client.connect(Callsign("N0CALL"), 'C', T0);
    REQUIRE(client.update(T0, packet) == CONN_PACKET.size());

    REQUIRE(client.update(T0 + CONNECT_RETRY_MS - 1, packet) == 0);

    size_t len = client.update(T0 + CONNECT_RETRY_MS, packet);
    REQUIRE(isPacket(packet, len, CONN_PACKET));
    REQUIRE(client.update(T0 + CONNECT_RETRY_MS + 1, packet) == 0);

    len = client.update(T0 + (2 * CONNECT_RETRY_MS), packet);
    REQUIRE(isPacket(packet, len, CONN_PACKET));
    REQUIRE(client.getState() == ReflectorState::CONNECTING);
}

TEST_CASE("Reflector client backs off when the link is refused",
          "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;

    client.connect(Callsign("N0CALL"), 'C', T0);
    REQUIRE(client.update(T0, packet) == CONN_PACKET.size());

    REQUIRE_FALSE(feed(client, NACK_PACKET, T0 + 20));
    REQUIRE(client.getState() == ReflectorState::REFUSED);

    // No request at the pace of the unanswered ones
    REQUIRE(client.update(T0 + CONNECT_RETRY_MS, packet) == 0);
    REQUIRE(client.update(T0 + REFUSED_RETRY_MS - 1, packet) == 0);
    REQUIRE(client.getState() == ReflectorState::REFUSED);

    size_t len = client.update(T0 + REFUSED_RETRY_MS, packet);
    REQUIRE(isPacket(packet, len, CONN_PACKET));
    REQUIRE(client.getState() == ReflectorState::CONNECTING);

    // A refused client is not linked: stream frames are not for it
    REQUIRE_FALSE(feedStream(client, 0x1234, 0, false, T0 + REFUSED_RETRY_MS));
}

TEST_CASE("Reflector client answers the keep-alive", "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;
    link(client, T0);

    REQUIRE_FALSE(feed(client, PING_PACKET, T0 + 3000));

    // One answer for each keep-alive
    size_t len = client.update(T0 + 3001, packet);
    REQUIRE(isPacket(packet, len, PONG_PACKET));
    REQUIRE(client.update(T0 + 3002, packet) == 0);
    REQUIRE(client.getState() == ReflectorState::CONNECTED);
}

TEST_CASE("Reflector client ignores a keep-alive when not linked",
          "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;

    REQUIRE_FALSE(feed(client, PING_PACKET, T0));
    REQUIRE(client.update(T0, packet) == 0);

    client.connect(Callsign("N0CALL"), 'C', T0);
    REQUIRE(client.update(T0, packet) == CONN_PACKET.size());
    REQUIRE_FALSE(feed(client, PING_PACKET, T0 + 10));
    REQUIRE(client.update(T0 + 11, packet) == 0);
    REQUIRE(client.getState() == ReflectorState::CONNECTING);
}

TEST_CASE("Reflector client links again when the keep-alive stops",
          "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;
    link(client, T0);

    // Keep-alives every three seconds hold the link well past the timeout
    int64_t now = T0;
    while (now < (T0 + (2 * KEEPALIVE_TIMEOUT_MS))) {
        now += 3000;
        feed(client, PING_PACKET, now);
        REQUIRE(client.update(now, packet) == PONG_PACKET.size());
    }

    // So does the traffic of the module
    now += 3000;
    REQUIRE(feedStream(client, 0x1234, 0, false, now));

    REQUIRE(client.update(now + KEEPALIVE_TIMEOUT_MS, packet) == 0);
    REQUIRE(client.getState() == ReflectorState::CONNECTED);

    // Then they stop: the link is lost
    size_t len = client.update(now + KEEPALIVE_TIMEOUT_MS + 1, packet);
    REQUIRE(isPacket(packet, len, CONN_PACKET));
    REQUIRE(client.getState() == ReflectorState::CONNECTING);

    REQUIRE_FALSE(feed(client, ACKN_PACKET, now + KEEPALIVE_TIMEOUT_MS + 50));
    REQUIRE(client.getState() == ReflectorState::CONNECTED);
}

TEST_CASE("Reflector client links again when the reflector drops it",
          "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;
    link(client, T0);

    // "DISC" with the callsign of the reflector
    std::array<uint8_t, 10> kick = PING_PACKET;
    std::copy(DISC_PACKET.begin(), DISC_PACKET.begin() + 4, kick.begin());

    REQUIRE_FALSE(feed(client, kick, T0 + 1000));
    REQUIRE(client.getState() == ReflectorState::CONNECTING);

    REQUIRE(client.update(T0 + 1000 + CONNECT_RETRY_MS - 1, packet) == 0);
    size_t len = client.update(T0 + 1000 + CONNECT_RETRY_MS, packet);
    REQUIRE(isPacket(packet, len, CONN_PACKET));
}

TEST_CASE("Reflector client leaves the reflector", "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;

    // Nothing to leave
    REQUIRE(client.disconnect(packet) == 0);

    link(client, T0);
    size_t len = client.disconnect(packet);
    REQUIRE(isPacket(packet, len, DISC_PACKET));
    REQUIRE(client.getState() == ReflectorState::IDLE);

    // The reflector's bare "DISC" answer and later traffic change nothing
    std::array<uint8_t, 4> answer = { 'D', 'I', 'S', 'C' };
    REQUIRE_FALSE(feed(client, answer, T0 + 10));
    REQUIRE_FALSE(feedStream(client, 0x1234, 0, false, T0 + 20));
    REQUIRE(client.update(T0 + CONNECT_RETRY_MS, packet) == 0);
    REQUIRE(client.getState() == ReflectorState::IDLE);
    REQUIRE(client.disconnect(packet) == 0);
}

TEST_CASE("Reflector client leaves while still asking for the link",
          "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;

    client.connect(Callsign("N0CALL"), 'C', T0);
    REQUIRE(client.update(T0, packet) == CONN_PACKET.size());

    size_t len = client.disconnect(packet);
    REQUIRE(isPacket(packet, len, DISC_PACKET));
    REQUIRE_FALSE(feed(client, ACKN_PACKET, T0 + 10));
    REQUIRE(client.getState() == ReflectorState::IDLE);
}

TEST_CASE("Reflector client ignores malformed datagrams", "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;
    link(client, T0);

    std::array<uint8_t, 3> tooShort = { 'P', 'I', 'N' };
    REQUIRE_FALSE(feed(client, tooShort, T0 + 1));
    REQUIRE(client.receive(nullptr, 0, T0 + 1) == ReflectorRx::NONE);

    // A keep-alive without its callsign
    std::array<uint8_t, 4> barePing = { 'P', 'I', 'N', 'G' };
    REQUIRE_FALSE(feed(client, barePing, T0 + 2));
    REQUIRE(client.update(T0 + 3, packet) == 0);

    // A stream frame with a damaged payload
    auto damaged = VOICE_FRAME;
    damaged[40] ^= 0x80;
    REQUIRE_FALSE(feed(client, damaged, T0 + 4));

    REQUIRE(client.getState() == ReflectorState::CONNECTED);
}

TEST_CASE("Reflector client hands out the stream frames it receives",
          "[m17][reflector]")
{
    ReflectorClient client;
    link(client, T0);

    REQUIRE(feed(client, VOICE_FRAME, T0 + 40));

    const IpFrame &frame = client.getFrame();
    REQUIRE(frame.getStreamId() == 0x1234);
    REQUIRE(frame.getFrameNumber() == 1);
    REQUIRE(frame.getLsf().valid());
    REQUIRE(frame.getLsf().getSource() == Callsign("AB1CD"));
    for (size_t i = 0; i < 16; i++)
        REQUIRE(frame.getPayload()[i] == i);

    // As they come: out of order, repeated, last or of another stream
    REQUIRE(feedStream(client, 0x1234, 5, false, T0 + 80));
    REQUIRE(client.getFrame().getFrameNumber() == 5);
    REQUIRE(feedStream(client, 0x1234, 3, false, T0 + 90));
    REQUIRE(client.getFrame().getFrameNumber() == 3);
    REQUIRE(feedStream(client, 0x1234, 3, false, T0 + 95));
    REQUIRE(feedStream(client, 0x1234, 6, true, T0 + 120));
    REQUIRE(client.getFrame().isLastFrame());
    REQUIRE(feedStream(client, 0x4321, 0, false, T0 + 160));
    REQUIRE(client.getFrame().getStreamId() == 0x4321);

    // A damaged datagram leaves the latest frame in place
    auto damaged = VOICE_FRAME;
    damaged[40] ^= 0x80;
    REQUIRE_FALSE(feed(client, damaged, T0 + 200));
    REQUIRE(client.getFrame().getStreamId() == 0x4321);
}

TEST_CASE("Reflector client hands out no stream frame unless linked",
          "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;

    REQUIRE_FALSE(feed(client, VOICE_FRAME, T0));

    client.connect(Callsign("N0CALL"), 'C', T0);
    client.update(T0, packet);
    REQUIRE_FALSE(feed(client, VOICE_FRAME, T0 + 10));
    REQUIRE(client.getState() == ReflectorState::CONNECTING);
}

TEST_CASE("Reflector client hands out the packets it receives",
          "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;

    // Not before the link is up
    ReflectorRx rx = client.receive(SMS_PACKET.data(), SMS_PACKET.size(), T0);
    REQUIRE(rx == ReflectorRx::NONE);

    link(client, T0);
    rx = client.receive(SMS_PACKET.data(), SMS_PACKET.size(), T0 + 10);
    REQUIRE(rx == ReflectorRx::PACKET);

    const IpPacket &received = client.getPacket();
    REQUIRE(received.size() == SMS_PACKET.size());
    REQUIRE(received.getLsf().getSource() == Callsign("N0CALL"));
    REQUIRE(received.getLsf().getDestination() == Callsign("AB1CD"));
    REQUIRE(received.payloadSize() == 4);
    REQUIRE(received.getPayload()[1] == 'H');

    // A packet is a sign of life of the link, as a stream frame is
    REQUIRE(client.update(T0 + 10 + KEEPALIVE_TIMEOUT_MS, packet) == 0);
    REQUIRE(client.getState() == ReflectorState::CONNECTED);

    // A damaged one is not handed out and leaves the latest in place
    auto damaged = SMS_PACKET;
    damaged[36] ^= 0x20;
    rx = client.receive(damaged.data(), damaged.size(), T0 + 20);
    REQUIRE(rx == ReflectorRx::NONE);
    REQUIRE(client.getPacket().getPayload()[2] == 'i');
}

TEST_CASE("Reflector client frames the outgoing stream", "[m17][reflector]")
{
    ReflectorClient client;
    packet_t packet;

    LinkSetupFrame lsf;
    lsf.setSource(Callsign("N0CALL"));
    payload_t payload;
    payload.fill(0x5A);

    // Nothing goes out without a link
    client.startStream(T0);
    REQUIRE(client.encodeStreamFrame(lsf, payload, false, packet) == 0);

    link(client, T0);
    client.startStream(T0);

    IpFrame frame;
    uint16_t streamId = 0;
    for (uint16_t fn = 0; fn < 5; fn++) {
        bool isLast = (fn == 4);
        size_t len = client.encodeStreamFrame(lsf, payload, isLast, packet);
        REQUIRE(len == IpFrame::SIZE);
        REQUIRE(frame.load(packet.data(), len));
        REQUIRE(frame.getFrameNumber() == fn);
        REQUIRE(frame.isLastFrame() == isLast);
        REQUIRE(frame.getLsf().getSource() == Callsign("N0CALL"));
        REQUIRE(frame.getPayload()[15] == 0x5A);

        // mrefd takes no stream with a zero identifier
        if (fn == 0)
            streamId = frame.getStreamId();

        REQUIRE(streamId != 0);
        REQUIRE(frame.getStreamId() == streamId);
    }

    // A new stream has a new identifier and starts again from frame zero
    client.startStream(T0);
    size_t len = client.encodeStreamFrame(lsf, payload, false, packet);
    REQUIRE(frame.load(packet.data(), len));
    REQUIRE(frame.getStreamId() != streamId);
    REQUIRE(frame.getStreamId() != 0);
    REQUIRE(frame.getFrameNumber() == 0);
}

TEST_CASE("Reflector client limits the outgoing stream", "[m17][reflector]")
{
    ReflectorClient client;

    // Without a link there is no stream to keep going
    client.startStream(T0);
    REQUIRE(client.streamOver(T0));

    link(client, T0);
    client.startStream(T0 + 100);
    REQUIRE_FALSE(client.streamOver(T0 + 100));
    REQUIRE_FALSE(client.streamOver(T0 + 99 + STREAM_MAX_MS));
    REQUIRE(client.streamOver(T0 + 100 + STREAM_MAX_MS));

    // Each stream has its own time
    client.startStream(T0 + 100 + STREAM_MAX_MS);
    REQUIRE_FALSE(client.streamOver(T0 + 140 + STREAM_MAX_MS));

    // A stream ends with the link it was going over
    const std::array<uint8_t, 4> dropped = { 'D', 'I', 'S', 'C' };
    feed(client, dropped, T0 + 180 + STREAM_MAX_MS);
    REQUIRE(client.getState() == ReflectorState::CONNECTING);
    REQUIRE(client.streamOver(T0 + 181 + STREAM_MAX_MS));
}
