/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 * SPDX-FileCopyrightText: Copyright 2016-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * After Lieven AI5US's slow data decoder (github.com/AI5US/OpenRTX, branch
 * dstar), itself after MMDVMHost's CDStarSlowData (GPL-2.0-or-later).
 */

#include "protocols/DSTAR/SlowDataDecoder.hpp"
#include <cstring>

using namespace DStar;

/// Data bytes of a block, after its mini-header.
static constexpr size_t BLOCK_DATA = SLOW_DATA_BLOCK_SIZE - 1;

/// Blocks of the text message.
static constexpr size_t TEXT_BLOCKS = MESSAGE_SIZE / BLOCK_DATA;

/// textBlocks once every message block came.
static constexpr uint8_t TEXT_COMPLETE = (1u << TEXT_BLOCKS) - 1u;

/// Low nibble of a mini-header: a length or a block number.
static constexpr uint8_t LOW_NIBBLE = 0x0F;

/// Mini-header of a code squelch block.
static constexpr uint8_t CODE_SQUELCH = 0xC2;

/// Last fast data mini-header: 28 bytes, the most a block holds (chapter 7,
/// as MMDVMHost's CDStarControl checks it).
static constexpr uint8_t FAST_DATA_LAST = 0x9C;

SlowDataDecoder::SlowDataDecoder()
{
    reset();
}

SlowDataDecoder::~SlowDataDecoder()
{
}

void SlowDataDecoder::reset()
{
    block.fill(0x00);
    textParts.fill(' ');
    text.fill('\0');
    headerParts.fill(0x00);
    lastHeader.clear();
    blockBytes = 0;
    textBlocks = 0;
    headerBytes = 0;
    squelchCode = 0;
    headerValid = false;
    blockVoice = true;
}

void SlowDataDecoder::sync()
{
    blockBytes = 0;
}

SlowDataEvent SlowDataDecoder::push(const uint8_t *in, const bool voice)
{
    blockVoice = (blockBytes == 0) ? voice : (blockVoice && voice);

    for (size_t i = 0; i < DATA_SIZE; i++)
        block[blockBytes + i] = in[i] ^ SLOW_DATA_SCRAMBLER[i];

    blockBytes += DATA_SIZE;
    if (blockBytes < SLOW_DATA_BLOCK_SIZE)
        return SlowDataEvent::NONE;

    blockBytes = 0;
    return decodeBlock();
}

bool SlowDataDecoder::header(Header &out) const
{
    if (headerValid)
        out = lastHeader;

    return headerValid;
}

SlowDataEvent SlowDataDecoder::decodeBlock()
{
    const uint8_t type = block[0] & SLOW_DATA_TYPE_MASK;
    const bool fast = ((type == SLOW_DATA_FAST)
                       || (type == SLOW_DATA_FAST_HIGH))
                   && (block[0] <= FAST_DATA_LAST);
    if (fast)
        return SlowDataEvent::FAST_DATA;

    // Noise: a header resend in progress is lost with it
    if (blockVoice == false) {
        headerBytes = 0;
        return SlowDataEvent::NONE;
    }

    if (block[0] == CODE_SQUELCH) {
        squelchCode = block[1];
        return SlowDataEvent::CODE_SQUELCH;
    }

    switch (type) {
        case SLOW_DATA_TEXT:
            return decodeText();

        case SLOW_DATA_HEADER:
            return decodeHeader();

        case SLOW_DATA_SIMPLE:
            return SlowDataEvent::SIMPLE_DATA;

        default:
            return SlowDataEvent::NONE;
    }
}

SlowDataEvent SlowDataDecoder::decodeText()
{
    const size_t part = block[0] & LOW_NIBBLE;
    if (part >= TEXT_BLOCKS)
        return SlowDataEvent::NONE;

    for (size_t i = 0; i < BLOCK_DATA; i++) {
        const char c = static_cast<char>(block[1 + i] & 0x7F);
        const bool printable = (c >= ' ') && (c <= '~');
        textParts[(part * BLOCK_DATA) + i] = printable ? c : ' ';
    }

    textBlocks |= static_cast<uint8_t>(1u << part);
    if (textBlocks != TEXT_COMPLETE)
        return SlowDataEvent::NONE;

    textBlocks = 0;

    size_t len = MESSAGE_SIZE;
    while ((len > 0) && (textParts[len - 1] == ' '))
        len--;

    memcpy(text.data(), textParts.data(), len);
    text[len] = '\0';
    return SlowDataEvent::TEXT;
}

SlowDataEvent SlowDataDecoder::decodeHeader()
{
    // Blocks of five bytes, the last one of one: a shorter block or the
    // 41st byte ends the header.
    size_t len = block[0] & LOW_NIBBLE;
    if (len > BLOCK_DATA)
        len = BLOCK_DATA;

    const size_t room = HEADER_SIZE - headerBytes;
    const size_t copy = (len < room) ? len : room;
    memcpy(&headerParts[headerBytes], &block[1], copy);
    headerBytes += copy;

    if (headerBytes < HEADER_SIZE) {
        // A short block before the end: the header is lost, start over
        if (len < BLOCK_DATA)
            headerBytes = 0;

        return SlowDataEvent::NONE;
    }

    headerBytes = 0;

    Header h;
    memcpy(h.data(), headerParts.data(), HEADER_SIZE);

    if (h.crcValid() == false) {
        // Some radios alter the resent header: retry with the clean up of
        // MMDVMHost's CDStarSlowData::getHeader()
        h.setFlag(0, h.flag(0)
                         & (FLAG1_INTERRUPTED | FLAG1_URGENT | FLAG1_REPEATER));
        h.setFlag(1, 0x00);
        h.setFlag(2, 0x00);
        for (size_t i = 3; i < HEADER_CRC_OFFSET; i++)
            h[i] &= 0x7F;

        if (h.crcValid() == false)
            return SlowDataEvent::NONE;
    }

    lastHeader = h;
    headerValid = true;
    return SlowDataEvent::HEADER;
}
