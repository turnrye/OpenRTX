/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DSTAR/FrameEncoder.hpp"
#include "core/conv_encoder.hpp"
#include "protocols/DSTAR/HeaderFec.hpp"
#include <cstring>

using namespace DStar;

/**
 * Get a bit of a byte array, in the order of the air.
 */
static uint8_t getBit(const uint8_t *buf, const size_t i)
{
    return (buf[i / 8] >> (i % 8)) & 1u;
}

/**
 * Set a bit of a byte array, in the order of the air.
 */
static void setBit(uint8_t *buf, const size_t i)
{
    buf[i / 8] |= static_cast<uint8_t>(1u << (i % 8));
}

FrameEncoder::FrameEncoder()
{
    reset();
}

FrameEncoder::~FrameEncoder()
{
}

void FrameEncoder::reset()
{
    slowData.reset();
    frameIndex = 0;
}

void FrameEncoder::setMessage(const char *text)
{
    slowData.setMessage(text);
}

void FrameEncoder::encodeHeader(const Header &header, codedHeader_t &out)
{
    codedHeader_t coded;
    coded.fill(0x00);

    ConvEncoder<3, 07, 05> conv;
    for (size_t t = 0; t < HeaderFec::STEPS; t++) {
        const uint8_t bit = (t < (HEADER_SIZE * 8)) ? getBit(header.data(), t) :
                                                      0;
        const uint8_t pair = conv.encode(bit);
        if ((pair & 1u) != 0)
            setBit(coded.data(), 2 * t);
        if ((pair & 2u) != 0)
            setBit(coded.data(), (2 * t) + 1);
    }

    out.fill(0x00);
    HeaderFec::Scrambler scrambler;
    for (size_t i = 0; i < HEADER_CODED_BITS; i++) {
        const uint8_t bit = getBit(coded.data(), HeaderFec::interleave(i));
        if ((bit ^ scrambler.next()) != 0)
            setBit(out.data(), i);
    }

    slowData.setHeader(header);
    frameIndex = 0;
}

void FrameEncoder::encodeFrame(const uint8_t *voice, frame_t &out)
{
    memcpy(out.data(), voice, VOICE_SIZE);

    if (frameIndex == 0)
        memcpy(&out[VOICE_SIZE], DATA_SYNC.data(), DATA_SIZE);
    else
        slowData.next(&out[VOICE_SIZE]);

    frameIndex++;
    if (frameIndex >= SUPERFRAME_FRAMES)
        frameIndex = 0;
}
