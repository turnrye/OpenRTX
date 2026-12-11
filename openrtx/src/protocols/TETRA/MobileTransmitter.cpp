/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <cstring>

#include "protocols/TETRA/MobileTransmitter.hpp"

using namespace TETRA;

constexpr size_t MobileTransmitter::BURST_MAX;
constexpr size_t MobileTransmitter::SPEECH_BITS;
constexpr size_t MobileTransmitter::GUARD_BITS;
constexpr uint16_t MobileTransmitter::FRAMES;
constexpr uint8_t MobileTransmitter::CONTROL_FRAME;
constexpr uint8_t MobileTransmitter::UPLINK_SLOTS;
constexpr uint16_t MobileTransmitter::FRAMES_MISSED;

static constexpr uint8_t MAIN_SLOT = 1; ///< Of the main control channel.
static constexpr uint8_t FRAMES_PER_MULTI = 18; ///< Frames of a multiframe.

MobileTransmitter::MobileTransmitter()
{
    init(0, 0, nullptr, nullptr, nullptr, 0);
}

MobileTransmitter::~MobileTransmitter()
{
}

void MobileTransmitter::init(const uint32_t issi, const uint32_t gssi,
                             const BurstSink sink, const SpeechSource speech,
                             void *user, const uint32_t slotSamples)
{
    mobile.init(issi, gssi);
    this->sink = sink;
    this->speech = speech;
    this->user = user;
    this->slotSamples = slotSamples;
    nextBlock = 0;
    lastFrame = FRAMES;
    mcc = 0;
    mnc = 0;
    colour = 0;
    callSlot = 0;
    traffic = false;
}

void MobileTransmitter::event(const struct tetra_event &ev)
{
    if (ev.type == TETRA_EV_CELL) {
        mcc = ev.u.cell->mcc;
        mnc = ev.u.cell->mnc;
        colour = ev.u.cell->colour_code;
    }

    mobile.event(ev);
}

void MobileTransmitter::slot(const struct tetra_time &time,
                             const uint32_t start)
{
    const uint16_t now = static_cast<uint16_t>(
        ((time.mn - 1) * FRAMES_PER_MULTI) + (time.fn - 1));
    if (now == lastFrame)
        return;

    // The procedures count every frame, those missed too
    uint16_t passed = 1;
    if (lastFrame < FRAMES)
        passed = static_cast<uint16_t>((now + FRAMES - lastFrame) % FRAMES);
    if (passed > FRAMES_MISSED)
        passed = FRAMES_MISSED;
    for (uint16_t i = 0; i < passed; i++)
        mobile.frame();
    lastFrame = now;

    // The slot of the uplink in this frame, from where the first slot of
    // the downlink frame started
    const uint8_t tn = (callSlot != 0) ? callSlot : MAIN_SLOT;
    const struct tetra_time uplink = { tn, time.fn, time.mn };
    const uint32_t first = start - ((time.tn - 1u) * slotSamples);

    frame(uplink, first + ((tn - 1u + UPLINK_SLOTS) * slotSamples));
}

void MobileTransmitter::lost()
{
    lastFrame = FRAMES;
    nextBlock = 0;
    traffic = false;
}

void MobileTransmitter::frame(const struct tetra_time &time,
                              const uint32_t start)
{
    uint8_t burst[BURST_MAX];
    size_t blocks = 0;

    // Speech starts with the permission to talk, and ends when the message
    // that gives it back has gone
    if ((mobile.state() == Mobile::State::TALKING) && (callSlot != 0))
        traffic = true;

    if (traffic) {
        talk(time, start);
        return;
    }

    // The rest of a long message, a block per slot granted
    const MobileUplink *message = mobile.continuation(blocks);
    if (message != nullptr) {
        if (nextBlock == 0)
            nextBlock = 1;

        MobileUplink::normalBurst((*message)[nextBlock], mcc, mnc, colour,
                                  burst);
        sink(user, Burst::NORMAL, burst, MobileUplink::NORMAL_BITS, time,
             start);
        if (++nextBlock >= blocks) {
            nextBlock = 0;
            mobile.continued();
        }
        return;
    }

    nextBlock = 0;
    message = mobile.pending(blocks, false);
    if (message == nullptr)
        return;

    MobileUplink::controlBurst((*message)[0], mcc, mnc, colour, burst);
    sink(user, Burst::CONTROL, burst, MobileUplink::BURST_BITS, time, start);
    mobile.sent();
}

void MobileTransmitter::talk(const struct tetra_time &time,
                             const uint32_t start)
{
    const bool granted = (mobile.state() == Mobile::State::TALKING);
    uint8_t burst[BURST_MAX];
    uint8_t frames[2 * SPEECH_BITS];

    if (time.fn == CONTROL_FRAME)
        return;

    // A message steals the first half of the burst, if it fits there; the
    // channel is ours, so it does not wait as a random access would
    size_t blocks = 0;
    MobileUplink::Block stolen;
    const MobileUplink *message = mobile.pending(blocks, true);
    if ((message != nullptr) && message->stolen(stolen)) {
        if (speech(user, frames, 1) == false)
            memset(frames, 0, sizeof(frames));

        MobileUplink::stealingBurst(stolen, frames, mcc, mnc, colour, burst);
        sink(user, Burst::STEALING, burst, MobileUplink::NORMAL_BITS, time,
             start);
        mobile.sent();
        traffic = granted;
        return;
    }

    if (granted == false) {
        // Nothing to say that the talk is over: it just ends
        traffic = false;
        return;
    }

    if (speech(user, frames, 2) == false)
        return;

    MobileUplink::trafficBurst(frames, &frames[SPEECH_BITS], mcc, mnc, colour,
                               burst);
    sink(user, Burst::TRAFFIC, burst, MobileUplink::NORMAL_BITS, time, start);
}
