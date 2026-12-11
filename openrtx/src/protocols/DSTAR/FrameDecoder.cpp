/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DSTAR/FrameDecoder.hpp"
#include "core/viterbi.hpp"
#include "protocols/DSTAR/HeaderFec.hpp"
#include <cerrno>
#include <cstring>

using namespace DStar;

/// Frame position before the first data sync of a transmission.
static constexpr uint8_t NOT_SYNCED = 0xFF;

/// Number of bits set in each nibble.
static constexpr uint8_t NIBBLE_BITS[] = {
    0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4,
};

/**
 * Count the bits two byte strings differ in.
 */
static uint8_t bitErrors(const uint8_t *a, const uint8_t *b, const size_t len)
{
    uint8_t errors = 0;

    for (size_t i = 0; i < len; i++) {
        const uint8_t x = a[i] ^ b[i];
        errors += NIBBLE_BITS[x & 0x0F] + NIBBLE_BITS[x >> 4];
    }

    return errors;
}

constexpr uint8_t FrameDecoder::SYNC_ERRORS;
constexpr uint8_t FrameDecoder::VOICE_ERRORS;
constexpr uint8_t FrameDecoder::FAST_BLOCKS;

FrameDecoder::FrameDecoder()
{
    reset();
}

FrameDecoder::~FrameDecoder()
{
}

void FrameDecoder::reset()
{
    slow.reset();
    frameIndex = NOT_SYNCED;
    fastBlocks = 0;
    fastLast = false;
    fastBefore = false;
    lastSync = false;
}

int FrameDecoder::decodeHeader(const softHeader_t &in, Header &out)
{
    using Decoder = Viterbi<3, 07, 05, HeaderFec::STEPS>;

    // Descramble and deinterleave: soft bit of each coded bit
    softHeader_t coded;
    HeaderFec::Scrambler scrambler;
    for (size_t i = 0; i < HEADER_CODED_BITS; i++) {
        uint8_t soft = in[i];
        if (scrambler.next() != 0)
            soft = Decoder::SOFT_ONE - soft;

        coded[HeaderFec::interleave(i)] = soft;
    }

    memset(out.data(), 0x00, HEADER_SIZE);

    Decoder viterbi;
    const uint32_t distance = viterbi.decode(
        [&coded](size_t i) { return coded[i]; }, HeaderFec::STEPS, true,
        [&out](size_t t, uint8_t bit) {
            if ((t < (HEADER_SIZE * 8)) && (bit != 0))
                out[t / 8] |= static_cast<uint8_t>(1u << (t % 8));
        });

    if (out.crcValid() == false)
        return -EBADMSG;

    // Round to the coded bits a hard decision would have corrected
    return static_cast<int>((distance + (Decoder::SOFT_ONE / 2))
                            / Decoder::SOFT_ONE);
}

SlowDataEvent FrameDecoder::decodeFrame(const frame_t &frame)
{
    const uint8_t *data = &frame[VOICE_SIZE];
    const bool syncMatch = bitErrors(data, DATA_SYNC.data(), DATA_SIZE)
                        <= SYNC_ERRORS;

    // A sync too damaged to match still comes every SUPERFRAME_FRAMES
    lastSync = syncMatch || (frameIndex == SUPERFRAME_FRAMES);

    SlowDataEvent event = SlowDataEvent::NONE;
    if (lastSync) {
        event = endSuperframe(syncMatch);
        slow.sync();
        frameIndex = 1;
    }

    voiceFrame.unpack(frame.data());
    const bool voice = voiceFrame.bitErrors() <= VOICE_ERRORS;

    // Fast data blocks before voice in a superframe were noise
    if (voice)
        fastBlocks = 0;

    // Slow data has no block boundary before the first sync
    if (lastSync || (frameIndex == NOT_SYNCED))
        return event;

    frameIndex++;

    event = slow.push(data, voice);
    if (event != SlowDataEvent::FAST_DATA)
        return event;

    if (fastBlocks < UINT8_MAX)
        fastBlocks++;

    return SlowDataEvent::NONE;
}

SlowDataEvent FrameDecoder::decodeEnd()
{
    return endSuperframe(true);
}

SlowDataEvent FrameDecoder::endSuperframe(const bool received)
{
    // Noise after a signal cut ends its superframes on the flywheel only
    const bool fast = received && (fastBlocks >= FAST_BLOCKS);

    fastBefore = fastLast;
    fastLast = fast;
    fastBlocks = 0;

    return fast ? SlowDataEvent::FAST_DATA : SlowDataEvent::NONE;
}
