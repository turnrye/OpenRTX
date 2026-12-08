/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include "protocols/M17/Datatypes.hpp"
#include "protocols/M17/JitterBuffer.hpp"

using namespace M17;

constexpr int64_t JitterBuffer::FRAME_MS;
constexpr uint8_t JitterBuffer::DEPTH;
constexpr uint8_t JitterBuffer::CAPACITY;
constexpr uint8_t JitterBuffer::MAX_STRETCH;
constexpr int64_t JitterBuffer::STREAM_TIMEOUT_MS;
constexpr std::array<uint8_t, JitterBuffer::CODEC_FRAME_SIZE>
    JitterBuffer::SILENCE;

// The slot of a frame is its number modulo the capacity: it has to stay the
// same slot when the frame number wraps around
static_assert((0x8000 % JitterBuffer::CAPACITY) == 0,
              "Buffer capacity must divide the range of the frame numbers");

JitterBuffer::JitterBuffer()
{
    reset();
}

JitterBuffer::~JitterBuffer()
{
}

void JitterBuffer::reset()
{
    clearSlots();
    out.clear();
    nextDue = 0;
    lastRx = 0;
    oldTime = 0;
    streamId = 0;
    oldStreamId = 0;
    nextFn = 0;
    lost = 0;
    dropped = 0;
    concealRun = 0;
    stretch = 0;
    state = State::IDLE;
    oldValid = false;
}

void JitterBuffer::push(const IpFrame &frame, const int64_t now)
{
    uint16_t id = frame.getStreamId();
    if (isStraggler(id, now))
        return;

    if ((state == State::IDLE) || (id != streamId))
        start(frame, now);

    lastRx = now;

    uint16_t offset;
    if (place(frame.getFrameNumber(), offset) == false) {
        dropped++;
        return;
    }

    size_t slot = (nextFn + offset) % CAPACITY;
    if (filled[slot]) {
        dropped++;
        return;
    }

    slots[slot] = frame;
    filled[slot] = true;
    count++;

    // Running again after having been dry for too long
    if (state == State::STARVED) {
        state = State::BUFFERING;
        nextDue = now + (DEPTH * FRAME_MS);
        stretch = 0;
    }
}

bool JitterBuffer::pop(const int64_t now)
{
    if (state == State::IDLE)
        return false;

    if ((now - lastRx) > STREAM_TIMEOUT_MS) {
        close(now, false);
        return false;
    }

    if (state == State::STARVED)
        return false;

    // A burst already longer than the usual depth has nothing to wait for
    bool burst = (state == State::BUFFERING) && (count > DEPTH);
    if (burst)
        nextDue = now;

    if (now < nextDue)
        return false;

    state = State::PLAYING;

    if (filled[nextFn % CAPACITY]) {
        take();
        if (out.isLastFrame())
            close(now, true);
    } else if (count > 0) {
        // Newer frames are here and this one is not: it is lost
        conceal();
        lost++;
        nextFn = (nextFn + 1) & FN_MASK;
    } else if (stretch < MAX_STRETCH) {
        // Nothing to play: hold the stream back, its next frame keeps its turn
        conceal();
        lost++;
        stretch++;
    } else {
        state = State::STARVED;
        return false;
    }

    // Keep the pace of the stream, without running after the time lost when
    // the caller was away
    nextDue += FRAME_MS;
    if ((now - nextDue) > FRAME_MS)
        nextDue = now;

    return true;
}

void JitterBuffer::start(const IpFrame &frame, const int64_t now)
{
    // A new stream taking over: what is still to come of the old one is late
    if (state != State::IDLE)
        close(now, true);

    streamId = frame.getStreamId();
    nextFn = frame.getFrameNumber();
    nextDue = now + (DEPTH * FRAME_MS);
    lost = 0;
    dropped = 0;
    concealRun = 0;
    stretch = 0;
    state = State::BUFFERING;

    // Link setup data for a frame concealed before any was played
    payload_t silence;
    std::copy(SILENCE.begin(), SILENCE.end(), silence.begin());
    std::copy(SILENCE.begin(), SILENCE.end(),
              silence.begin() + CODEC_FRAME_SIZE);
    out = frame;
    out.setPayload(silence);
}

void JitterBuffer::close(const int64_t now, const bool ended)
{
    clearSlots();
    oldStreamId = streamId;
    oldTime = now;
    oldValid = ended;
    state = State::IDLE;
}

bool JitterBuffer::isStraggler(const uint16_t id, const int64_t now) const
{
    if ((oldValid == false) || (id != oldStreamId))
        return false;

    // The stream being received is never the old one
    if ((state != State::IDLE) && (id == streamId))
        return false;

    return (now - oldTime) <= STREAM_TIMEOUT_MS;
}

void JitterBuffer::clearSlots()
{
    filled.fill(false);
    count = 0;
}

void JitterBuffer::skip(const uint16_t frames)
{
    uint16_t slotsToDrop = std::min<uint16_t>(frames, CAPACITY);

    for (uint16_t i = 0; i < slotsToDrop; i++) {
        size_t slot = (nextFn + i) % CAPACITY;
        if (filled[slot]) {
            filled[slot] = false;
            count--;
            dropped++;
        }
    }

    nextFn = (nextFn + frames) & FN_MASK;
}

bool JitterBuffer::place(const uint16_t frameNum, uint16_t &offset)
{
    offset = (frameNum - nextFn) & FN_MASK;

    // After running dry the playout starts over from whatever comes next
    if ((state == State::STARVED) && (offset < FN_HALF_RANGE)) {
        skip(offset);
        offset = 0;
        return true;
    }

    if (offset >= FN_HALF_RANGE) {
        // A frame older than the next to play. While nothing was played it
        // can still become the first one, if the buffer has room behind
        uint16_t back = (nextFn - frameNum) & FN_MASK;
        uint16_t span = 0;
        for (uint16_t i = 0; i < CAPACITY; i++) {
            if (filled[(nextFn + i) % CAPACITY])
                span = i + 1;
        }

        if ((state != State::BUFFERING) || ((back + span) > CAPACITY))
            return false;

        nextFn = frameNum;
        offset = 0;
        return true;
    }

    // A frame too far ahead: drop the oldest ones, down to the usual depth
    if (offset >= CAPACITY) {
        skip(offset - (DEPTH - 1));
        offset = DEPTH - 1;
    }

    return true;
}

void JitterBuffer::take()
{
    size_t slot = nextFn % CAPACITY;

    out = slots[slot];
    filled[slot] = false;
    count--;
    nextFn = (nextFn + 1) & FN_MASK;
    concealRun = 0;
    stretch = 0;
}

void JitterBuffer::conceal()
{
    payload_t payload;
    const uint8_t *last = out.getPayload() + CODEC_FRAME_SIZE;

    // Repeat the last 20 ms played for the first missing frame, then silence
    if (concealRun > 0)
        last = SILENCE.data();

    std::copy(last, last + CODEC_FRAME_SIZE, payload.begin());
    std::copy(last, last + CODEC_FRAME_SIZE,
              payload.begin() + CODEC_FRAME_SIZE);
    out.setPayload(payload);

    if (concealRun < UINT8_MAX)
        concealRun++;
}
