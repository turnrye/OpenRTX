/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * core/peer's packet port: a UI's packet descriptors served by the radio's
 * rtx stage over a simulated line. The radio's rtx is a stand-in that takes
 * one receive and one transmit descriptor, as a packet mode does.
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>

extern "C" {
#include "core/cps.h"
}
#include "core/peer.h"
#include "core/settings.h"
#include "core/state.h"
#include "Packets.hpp"
#include "RadioNode.hpp"
#include "UiNode.hpp"
#include "chardev_loopback.hpp"

using namespace peer;

static constexpr uint32_t LINE_RATE = 3840; // 38400 baud, 8N1
static constexpr long long STEP_MS = 5;

/* The radio's packet mode */
static struct pktDesc *modeRx;
static struct pktDesc *modeTx;
static bool modeTakesPackets;
static std::vector<std::vector<uint8_t>> modeSent;

static int fakeRx(struct pktDesc *p)
{
    if (!modeTakesPackets)
        return -ENOTSUP;
    if (modeRx != nullptr)
        return -EAGAIN;
    p->status = PKT_STATUS_SUBMITTED;
    modeRx = p;
    return 0;
}

static int fakeTx(struct pktDesc *p)
{
    if (!modeTakesPackets)
        return -ENOTSUP;
    if (modeTx != nullptr)
        return -EBUSY;
    p->status = PKT_STATUS_SUBMITTED;
    modeTx = p;
    return 0;
}

/** The mode hears a frame. */
static bool modeHears(const std::vector<uint8_t> &f)
{
    if (modeRx == nullptr)
        return false;
    memcpy(modeRx->buffer, f.data(), f.size());
    modeRx->res = static_cast<ssize_t>(f.size());
    modeRx->status = PKT_STATUS_DONE;
    modeRx = nullptr;
    return true;
}

/** The mode's transmission ends. */
static void modeSends(ssize_t result)
{
    REQUIRE(modeTx != nullptr);
    const uint8_t *b = static_cast<const uint8_t *>(modeTx->buffer);
    modeSent.emplace_back(b, b + modeTx->size);
    modeTx->res = (result == 0) ? static_cast<ssize_t>(modeTx->size) : result;
    modeTx->status = (result < 0) ? PKT_STATUS_ERROR : PKT_STATUS_DONE;
    modeTx = nullptr;
}

struct Rig {
    Rig() : now(1000)
    {
        modeRx = nullptr;
        modeTx = nullptr;
        modeTakesPackets = true;
        modeSent.clear();

        rst = blankState();
        us = blankState();
        pthread_mutex_init(&rm, nullptr);
        rlink = { w.end(0), LINE_RATE, PEER_LINK_FRONT, 0 };
        ulink = { w.end(1), LINE_RATE, 0, 0 };
        memset(&rtarget, 0, sizeof(rtarget));

        radio.reset(new RadioNode(&rlink, 1, &rtarget, rst, rm, 0x55));
        ui.reset(new UiNode(&ulink, 1, nullptr, us));
        relay.reset(new PacketRelay(*radio, fakeRx, fakeTx));
        proxy.reset(new PacketProxy(*ui));
    }

    ~Rig()
    {
        relay.reset();
        proxy.reset();
        ui.reset();
        radio.reset();
    }

    static state_t blankState()
    {
        state_t s;
        memset(&s, 0, sizeof(s));
        s.channel = cps_getDefaultChannel();
        s.vfo_channel = s.channel;
        s.settings = default_settings;
        return s;
    }

    void run(const long long ms)
    {
        const long long end = now + ms;
        while (now < end) {
            radio->task(now);
            relay->task(now, OPMODE_APRS, 1);
            ui->task(now);
            proxy->task(now);
            now += STEP_MS;
        }
    }

    LoopbackPair w;
    struct peerLink rlink, ulink;
    struct peerTarget rtarget;
    state_t rst, us;
    pthread_mutex_t rm;
    std::unique_ptr<RadioNode> radio;
    std::unique_ptr<UiNode> ui;
    std::unique_ptr<PacketRelay> relay;
    std::unique_ptr<PacketProxy> proxy;
    long long now;
};

static std::vector<uint8_t> frame(size_t n, uint8_t seed)
{
    std::vector<uint8_t> f(n);
    for (size_t i = 0; i < n; i++)
        f[i] = static_cast<uint8_t>(seed + 3 * i);
    return f;
}

TEST_CASE("Peer packets: a frame the radio hears fills the UI's descriptor",
          "[peer][packets]")
{
    Rig r;
    r.run(500);
    REQUIRE(r.ui->synced());
    REQUIRE(modeRx != nullptr); // the relay submitted one

    uint8_t buf[PACKET_MAX];
    struct pktDesc d = { PKT_STATUS_IDLE, buf, sizeof(buf), 0 };
    REQUIRE(r.proxy->addRx(&d) == 0);
    CHECK(d.status == PKT_STATUS_SUBMITTED);

    const auto f = frame(PACKET_MAX, 7);
    REQUIRE(modeHears(f));
    r.run(300);

    REQUIRE(d.status == PKT_STATUS_DONE);
    REQUIRE(d.res == static_cast<ssize_t>(f.size()));
    CHECK(memcmp(buf, f.data(), f.size()) == 0);
    CHECK(r.relay->stats().rx == 1);

    // The relay took another descriptor for the next frame
    CHECK(modeRx != nullptr);
}

TEST_CASE("Peer packets: frames before a descriptor wait in the backlog",
          "[peer][packets]")
{
    Rig r;
    r.run(500);

    const auto a = frame(40, 1);
    const auto b = frame(50, 2);
    const auto c = frame(60, 3);
    for (const auto *f : { &a, &b, &c }) {
        REQUIRE(modeHears(*f));
        r.run(100);
    }

    // Two kept, the oldest dropped
    uint8_t buf[PACKET_MAX];
    struct pktDesc d = { PKT_STATUS_IDLE, buf, sizeof(buf), 0 };
    REQUIRE(r.proxy->addRx(&d) == 0);
    REQUIRE(d.status == PKT_STATUS_DONE);
    CHECK(d.res == 50);
    d.status = PKT_STATUS_IDLE;
    REQUIRE(r.proxy->addRx(&d) == 0);
    REQUIRE(d.status == PKT_STATUS_DONE);
    CHECK(d.res == 60);
}

TEST_CASE("Peer packets: a UI's frame goes out and its descriptor completes",
          "[peer][packets]")
{
    Rig r;
    r.run(500);

    auto f = frame(100, 9);
    struct pktDesc d = { PKT_STATUS_IDLE, f.data(), f.size(), 0 };
    REQUIRE(r.proxy->addTx(&d) == 0);
    CHECK(d.status == PKT_STATUS_SUBMITTED);

    // A second one waits its turn
    auto g = frame(10, 1);
    struct pktDesc e = { PKT_STATUS_IDLE, g.data(), g.size(), 0 };
    CHECK(r.proxy->addTx(&e) == -EBUSY);

    r.run(300);
    REQUIRE(modeTx != nullptr);
    CHECK(d.status == PKT_STATUS_SUBMITTED);

    modeSends(0);
    r.run(300);
    REQUIRE(modeSent.size() == 1);
    CHECK(modeSent[0] == f);
    CHECK(d.status == PKT_STATUS_DONE);
    CHECK(d.res == 100);
    CHECK(r.relay->stats().tx == 1);
}

TEST_CASE("Peer packets: a frame the radio's mode refuses fails at the UI",
          "[peer][packets]")
{
    Rig r;
    r.run(500);
    modeTakesPackets = false;

    auto f = frame(20, 4);
    struct pktDesc d = { PKT_STATUS_IDLE, f.data(), f.size(), 0 };
    REQUIRE(r.proxy->addTx(&d) == 0);
    r.run(300);

    CHECK(d.status == PKT_STATUS_ERROR);
    CHECK(d.res == -ENOTSUP);
    CHECK(r.relay->stats().txFail == 1);
}

TEST_CASE("Peer packets: a frame with no answer times out", "[peer][packets]")
{
    Rig r;
    r.run(500);

    auto f = frame(20, 4);
    struct pktDesc d = { PKT_STATUS_IDLE, f.data(), f.size(), 0 };
    REQUIRE(r.proxy->addTx(&d) == 0);
    r.run(300);
    REQUIRE(modeTx != nullptr); // the mode keeps it, never ends

    r.run(16000);
    CHECK(d.status == PKT_STATUS_ERROR);
    CHECK(d.res == -ETIMEDOUT);
}

TEST_CASE("Peer packets: the radio forwards a frame heard elsewhere",
          "[peer][packets]")
{
    Rig r;
    r.run(500);

    uint8_t buf[PACKET_MAX];
    struct pktDesc d = { PKT_STATUS_IDLE, buf, sizeof(buf), 0 };
    REQUIRE(r.proxy->addRx(&d) == 0);

    const auto f = frame(30, 5);
    REQUIRE(r.relay->forward(OPMODE_APRS, 0, f.data(), f.size()) == 0);
    r.run(300);
    REQUIRE(d.status == PKT_STATUS_DONE);
    CHECK(d.res == 30);
}

TEST_CASE("Peer packets: without the link nothing is sent", "[peer][packets]")
{
    Rig r;

    auto f = frame(20, 4);
    struct pktDesc d = { PKT_STATUS_IDLE, f.data(), f.size(), 0 };
    CHECK(r.proxy->addTx(&d) == -ENOTCONN);
    CHECK(d.status == PKT_STATUS_IDLE);
}

TEST_CASE("Peer packets: a frame sent as the radio drops the link still goes",
          "[peer][packets]")
{
    Rig r;
    r.run(500);
    REQUIRE(r.ui->synced());

    // The radio hears nothing from the UI for longer than it waits, while
    // the UI's own view of the link stays up: its next frame is a packet
    for (int i = 0; i < 500; i++) {
        r.radio->task(r.now);
        r.relay->task(r.now, OPMODE_APRS, 1);
        r.now += STEP_MS;
    }

    auto f = frame(30, 2);
    struct pktDesc d = { PKT_STATUS_IDLE, f.data(), f.size(), 0 };
    REQUIRE(r.proxy->addTx(&d) == 0);
    r.run(300);
    REQUIRE(modeTx != nullptr);
    modeSends(0);
    r.run(300);
    CHECK(d.status == PKT_STATUS_DONE);
}
