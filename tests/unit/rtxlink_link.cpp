/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <vector>

#include "core/rtxlink/FrameCodec.hpp"
#include "core/rtxlink/Link.hpp"
#include "chardev_loopback.hpp"

using namespace rtxlink;

static constexpr size_t PEER_PAYLOAD = 300;
static constexpr uint8_t PORT_A = 0x10;
static constexpr uint8_t PORT_B = 0x11;

/**
 * What a service received.
 */
struct Received {
    std::vector<std::vector<uint8_t>> frames;
};

static void collect(void *ctx, const uint8_t port, const uint8_t *payload,
                    const size_t len, const long long now)
{
    (void)port;
    (void)now;
    static_cast<Received *>(ctx)->frames.emplace_back(payload, payload + len);
}

/**
 * Both ends of a loopback, each with a link of two services.
 */
struct Pair {
    Pair() :
        svc0{ { collect, &a0, PORT_A, 1 }, { collect, &b0, PORT_B, 1 } },
        svc1{ { collect, &a1, PORT_A, 1 }, { collect, &b1, PORT_B, 1 } },
        link0(wire.end(0), svc0, 2, rx0, tx0, PEER_PAYLOAD),
        link1(wire.end(1), svc1, 2, rx1, tx1, PEER_PAYLOAD)
    {
    }

    LoopbackPair wire;
    Received a0, b0, a1, b1;
    Service svc0[2], svc1[2];
    uint8_t rx0[FrameCodec::frameSize(PEER_PAYLOAD)];
    uint8_t tx0[FrameCodec::frameSize(PEER_PAYLOAD)];
    uint8_t rx1[FrameCodec::frameSize(PEER_PAYLOAD)];
    uint8_t tx1[FrameCodec::frameSize(PEER_PAYLOAD)];
    Link link0, link1;
};

TEST_CASE("rtxlink link delivers frames to the service of their port",
          "[rtxlink][link]")
{
    Pair p;
    const uint8_t hello[] = { 1, 2, 3 };
    const uint8_t zero[] = { 0, 0, 0, 0 };

    REQUIRE(p.link0.send(PORT_A, hello, sizeof(hello)) == 0);
    REQUIRE(p.link0.send(PORT_B, zero, sizeof(zero)) == 0);
    REQUIRE(p.link0.send(0x7F, hello, sizeof(hello)) == 0);
    REQUIRE(p.link0.send(PORT_A, nullptr, 0) == 0);
    p.link1.task(0);

    REQUIRE(p.a1.frames.size() == 2);
    REQUIRE(p.a1.frames[0] == std::vector<uint8_t>(hello, hello + 3));
    REQUIRE(p.a1.frames[1].empty());
    REQUIRE(p.b1.frames.size() == 1);
    REQUIRE(p.b1.frames[0] == std::vector<uint8_t>(zero, zero + 4));
    REQUIRE(p.link1.dropped() == 0);

    // And the other way
    REQUIRE(p.link1.send(PORT_B, hello, sizeof(hello)) == 0);
    p.link0.task(0);
    REQUIRE(p.b0.frames.size() == 1);
}

TEST_CASE("rtxlink link refuses a payload longer than the link carries",
          "[rtxlink][link]")
{
    Pair p;
    std::vector<uint8_t> big(PEER_PAYLOAD + 1, 0x55);

    REQUIRE(p.link0.send(PORT_A, big.data(), big.size()) == -EMSGSIZE);
    REQUIRE(p.wire.written(0) == 0);

    big.pop_back();
    REQUIRE(p.link0.send(PORT_A, big.data(), big.size()) == 0);
    p.link1.task(0);
    REQUIRE(p.a1.frames.size() == 1);
    REQUIRE(p.a1.frames[0].size() == PEER_PAYLOAD);
}

TEST_CASE("rtxlink link drops a corrupted frame and keeps the next",
          "[rtxlink][link]")
{
    Pair p;
    const uint8_t first[] = { 0xAA, 0xBB, 0xCC };
    const uint8_t second[] = { 0x11, 0x22 };

    // Flip a payload bit of the first frame only
    p.wire.corrupt(0, [](uint8_t b, size_t pos) {
        return (pos == FrameCodec::HEADER_SIZE) ? (b ^ 0x01) : b;
    });
    p.link0.send(PORT_A, first, sizeof(first));
    p.link0.send(PORT_A, second, sizeof(second));
    p.link1.task(0);

    REQUIRE(p.a1.frames.size() == 1);
    REQUIRE(p.a1.frames[0] == std::vector<uint8_t>(second, second + 2));
    REQUIRE(p.link1.dropped() == 1);
}

TEST_CASE("rtxlink link resynchronises after a corrupted length",
          "[rtxlink][link]")
{
    Pair p;
    const uint8_t first[] = { 0xAA, 0xBB, 0xCC };
    const uint8_t second[] = { 0x11, 0x22 };

    // The length's high byte announces more than the link carries: the
    // decoder must not wait for it
    p.wire.corrupt(0,
                   [](uint8_t b, size_t pos) { return (pos == 3) ? 0x7F : b; });
    p.link0.send(PORT_A, first, sizeof(first));
    p.link0.send(PORT_B, second, sizeof(second));
    p.link1.task(0);

    REQUIRE(p.a1.frames.empty());
    REQUIRE(p.b1.frames.size() == 1);
    REQUIRE(p.link1.dropped() == 1);
}

TEST_CASE("rtxlink link drops a frame which takes too long", "[rtxlink][link]")
{
    Pair p;
    const uint8_t payload[] = { 1, 2, 3, 4 };

    p.link0.send(PORT_A, payload, sizeof(payload));

    // Half the frame now, the rest after the timeout
    std::deque<uint8_t> &bytes = p.wire.inFlight(0);
    std::deque<uint8_t> rest(bytes.begin() + 5, bytes.end());
    bytes.erase(bytes.begin() + 5, bytes.end());
    p.link1.task(0);
    bytes.insert(bytes.end(), rest.begin(), rest.end());
    p.link1.task(FrameCodec::TIMEOUT_MS + 1);

    REQUIRE(p.a1.frames.empty());
    REQUIRE(p.link1.dropped() == 1);

    // The line is usable again
    p.link0.send(PORT_A, payload, sizeof(payload));
    p.link1.task(FrameCodec::TIMEOUT_MS + 2);
    REQUIRE(p.a1.frames.size() == 1);
}

TEST_CASE("rtxlink link takes frames split over many reads", "[rtxlink][link]")
{
    Pair p;
    std::vector<uint8_t> payload(PEER_PAYLOAD);
    for (size_t i = 0; i < payload.size(); i++)
        payload[i] = static_cast<uint8_t>(i);

    p.link0.send(PORT_B, payload.data(), payload.size());
    std::deque<uint8_t> all = p.wire.inFlight(0);
    p.wire.inFlight(0).clear();

    for (size_t i = 0; i < all.size(); i++) {
        p.wire.inFlight(0).push_back(all[i]);
        p.link1.task(static_cast<long long>(i / 40));
    }

    REQUIRE(p.b1.frames.size() == 1);
    REQUIRE(p.b1.frames[0] == payload);
}
