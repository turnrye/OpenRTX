/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/peer.h"
#include "core/state.h"
#include "core/utils.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include <cerrno>
#include <new>

#if defined(CONFIG_PEER_RADIO)
#include "RadioNode.hpp"
#elif defined(CONFIG_PEER_UI)
#include "UiNode.hpp"
#include "peer_storage.h"
#else
#error core/peer needs CONFIG_PEER_RADIO or CONFIG_PEER_UI
#endif

#if (defined(CONFIG_PEER_RADIO) && defined(CONFIG_APRS)) \
    || (defined(CONFIG_PEER_UI) && defined(CONFIG_MESSAGES))
#define PEER_PACKETS
#include "Packets.hpp"
#endif

using namespace peer;

/// How long a UI's shutdown waits for its settings to be written back
static constexpr unsigned SHUTDOWN_FLUSH_MS = 1000;
/// How long it then waits for the shutdown message to go out, and how often
/// it looks
static constexpr long long SHUTDOWN_SEND_MS = 200;
static constexpr unsigned SHUTDOWN_POLL_MS = 5;

static const struct peerTarget *tgt;

#if defined(CONFIG_PEER_RADIO)
static RadioNode *node;

/**
 * A number different at every boot: the time of the clock and the time
 * since power-on, mixed.
 */
static uint32_t bootEpoch()
{
    uint32_t h = 0x811C9DC5u;
#ifdef CONFIG_RTC
    datetime_t t = platform_getCurrentTime();
    h = fnv1a(h, (t.year << 24) | (t.month << 16) | (t.date << 8) | t.hour);
    h = fnv1a(h, (t.minute << 8) | t.second);
#endif
    h = fnv1a(h, static_cast<uint32_t>(getTick()));

    return h;
}
#else
static UiNode *node;
#endif

#ifdef PEER_PACKETS
#if defined(CONFIG_PEER_RADIO)
static PacketRelay *packets;
#else
static PacketProxy *packets;
#endif
#endif

int peer_init(const struct peerLink *links, size_t n,
              const struct peerTarget *target)
{
    if ((n == 0) || (n > MAX_LINKS))
        return -EINVAL;

    tgt = target;
#if defined(CONFIG_PEER_RADIO)
    node = new (std::nothrow)
        RadioNode(links, n, target, state, state_mutex, bootEpoch());
#else
    node = new (std::nothrow) UiNode(links, n, target, state);
#endif

    if (node == nullptr)
        return -ENOMEM;

#ifdef PEER_PACKETS
#if defined(CONFIG_PEER_RADIO)
    packets = new (std::nothrow)
        PacketRelay(*node, rtx_addPacketRx, rtx_addPacketTx);
#else
    packets = new (std::nothrow) PacketProxy(*node);
#endif
    if (packets == nullptr)
        return -ENOMEM;
#endif

    return 0;
}

void peer_task()
{
    long long now = getTick();

    if ((tgt != nullptr) && (tgt->poll != nullptr))
        tgt->poll(now);

    node->task(now);
#if defined(CONFIG_PEER_UI)
    peerStorage_task(now);
#endif

#if defined(PEER_PACKETS) && defined(CONFIG_PEER_RADIO)
    uint8_t receiver = 0;
#ifdef CONFIG_DUAL_RX
    receiver = state.selected;
#endif
    packets->task(now, rtx_getStatus()->opMode, receiver);
#elif defined(PEER_PACKETS)
    packets->task(now);
#endif
}

int peer_packetRx(struct pktDesc *packet)
{
#if defined(PEER_PACKETS) && defined(CONFIG_PEER_UI)
    return (packets != nullptr) ? packets->addRx(packet) : -ENODEV;
#else
    (void)packet;
    return -ENOSYS;
#endif
}

int peer_packetTx(struct pktDesc *packet)
{
#if defined(PEER_PACKETS) && defined(CONFIG_PEER_UI)
    return (packets != nullptr) ? packets->addTx(packet) : -ENODEV;
#else
    (void)packet;
    return -ENOSYS;
#endif
}

void peer_packetStats(uint16_t out[4])
{
#if defined(PEER_PACKETS) && defined(CONFIG_PEER_RADIO)
    const PacketRelay::Stats st = (packets != nullptr) ? packets->stats() :
                                                         PacketRelay::Stats();
    out[0] = st.rx;
    out[1] = st.lost;
    out[2] = st.tx;
    out[3] = st.txFail;
#else
    for (int i = 0; i < 4; i++)
        out[i] = 0;
#endif
}

int peer_packetForward(uint8_t mode, uint8_t receiver, const uint8_t *frame,
                       size_t len)
{
#if defined(PEER_PACKETS) && defined(CONFIG_PEER_RADIO)
    return (packets != nullptr) ? packets->forward(mode, receiver, frame, len) :
                                  -ENODEV;
#else
    (void)mode;
    (void)receiver;
    (void)frame;
    (void)len;
    return -ENOSYS;
#endif
}

bool peer_linkUp()
{
    return (node != nullptr) && node->linkUp();
}

bool peer_synced()
{
#if defined(CONFIG_PEER_UI)
    return (node != nullptr) && node->synced();
#else
    return true;
#endif
}

void peer_uiSync()
{
#if defined(CONFIG_PEER_UI)
    if (node != nullptr)
        node->sync();
#endif
}

#ifdef CONFIG_DUAL_RX
void peer_selectOtherTuner()
{
#if defined(CONFIG_PEER_UI)
    if (node != nullptr)
        node->selectOtherTuner();
#endif
}
#endif

int32_t peer_value(enum peerValue value)
{
    return (node != nullptr) ? node->value(value) : 0;
}

void peer_setValue(enum peerValue value, int32_t v)
{
    if (node != nullptr)
        node->setValue(value, v);
}

bool peer_getTime(datetime_t *t)
{
    return (node != nullptr) && node->time(*t);
}

void peer_setTime(const datetime_t *t)
{
    if (node != nullptr)
        node->setTime(*t);
}

void peer_setCall(const struct peerCall *call)
{
    if (node != nullptr)
        node->setCall(*call);
}

bool peer_getCall(struct peerCall *call)
{
    return (node != nullptr) && node->call(*call);
}

void peer_setKeys(uint8_t source, uint32_t held)
{
    if (node != nullptr)
        node->setKeys(source, held);
}

uint32_t peer_keys()
{
    return (node != nullptr) ? node->keys() : 0;
}

int peer_sendTarget(uint8_t port, const uint8_t *payload, size_t len)
{
    if (node == nullptr)
        return -ENODEV;

    return node->sendTarget(port, payload, len);
}

void peer_powerOff()
{
    if (node != nullptr)
        node->powerOff(getTick());
}

bool peer_powerOffDone()
{
    return (node == nullptr) || node->powerOffDone(getTick());
}

bool peer_powerOffAsked()
{
    return (node != nullptr) && node->powerOffAsked();
}

void peer_shutdown()
{
    if (node == nullptr)
        return;

#if defined(CONFIG_PEER_UI)
    peerStorage_flush(SHUTDOWN_FLUSH_MS);
#endif
    node->shutdown();

    // The thread that runs peer_task() has stopped by now: send it here
    const long long end = getTick() + SHUTDOWN_SEND_MS;
    while (!node->shutdownSent() && (getTick() < end)) {
        node->task(getTick());
        sleepFor(0, SHUTDOWN_POLL_MS);
    }
}

int peer_store(bool write, uint8_t kind, uint32_t index, uint8_t *data,
               size_t *len, unsigned timeout)
{
#if defined(CONFIG_PEER_UI)
    if (node == nullptr)
        return -ENODEV;

    return node->store(write, kind, index, data, len, timeout);
#else
    (void)write;
    (void)kind;
    (void)index;
    (void)data;
    (void)len;
    (void)timeout;
    return -ENOTSUP;
#endif
}

uint8_t peer_storeState(uint16_t *gen)
{
#if defined(CONFIG_PEER_UI)
    if (node != nullptr)
        return node->storeState(gen);
#else
    (void)gen;
#endif
    return 0xFF;
}
