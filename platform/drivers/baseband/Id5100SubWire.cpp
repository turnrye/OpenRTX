/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit: the SUB probe and the peer SUB's line on port H, see
 * Id5100SubWire.hpp.
 */
#include "Id5100SubWire.hpp"
#include "Id5100Bus.hpp"
#include "Id5100SubLine.hpp"
#include "interfaces/delays.h"
#include <new>

namespace id5100
{

namespace
{

constexpr unsigned LINE_PERIOD_MS = 2; ///< The line's poll, ms
constexpr unsigned BURSTS_PER_POLL = 8;

const SubLine::Wire wire = { subBurst, subAttention };

alignas(SubLine) uint8_t lineMem[sizeof(SubLine)];
alignas(SubPeer) uint8_t peerMem[sizeof(SubPeer)];
SubLine *line = nullptr;
SubPeer *peer = nullptr;

void *lineThread(void *)
{
    for (;;) {
        line->poll(BURSTS_PER_POLL);
        peer->task(getTick());
        line->poll(BURSTS_PER_POLL);
        sleepFor(0, LINE_PERIOD_MS);
    }

    return nullptr;
}

} // namespace

SubKind subProbe(unsigned windowMs)
{
    for (unsigned t = 0; t <= windowMs; t += 2) {
        if (subAttention())
            return SubKind::Peer;
        sleepFor(0, 2);
    }

    return SubKind::Stock;
}

SubPeer &subPeerStart()
{
    if (peer != nullptr)
        return *peer;

    line = new (lineMem) SubLine(wire);
    peer = new (peerMem) SubPeer(line->dev(), static_cast<uint32_t>(getTick()));

    pthread_attr_t attr;
    pthread_t t;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 2048);
    pthread_create(&t, &attr, lineThread, nullptr);

    return *peer;
}

bool subPeerWaitApplied(unsigned ms)
{
    if (peer == nullptr)
        return false;

    const uint32_t want = peer->version();
    for (unsigned t = 0; t <= ms; t += 2) {
        if (static_cast<int32_t>(peer->applied() - want) >= 0)
            return true;
        sleepFor(0, 2);
    }

    return false;
}

unsigned subLineBursts()
{
    return (line != nullptr) ? line->bursts() : 0;
}

unsigned subLineFailed()
{
    return (line != nullptr) ? line->failed() : 0;
}

} // namespace id5100
