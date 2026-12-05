/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 * SPDX-FileCopyrightText: Copyright 2016-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * After Lieven AI5US's slow data encoder (github.com/AI5US/OpenRTX, branch
 * dstar), itself after MMDVMHost's CDStarSlowData (GPL-2.0-or-later).
 */

#include "protocols/DSTAR/SlowDataEncoder.hpp"
#include <cstring>

using namespace DStar;

/// Data bytes of a block, after its mini-header.
static constexpr size_t BLOCK_DATA = SLOW_DATA_BLOCK_SIZE - 1;

/// Frames of a superframe carrying slow data: 1 to 20.
static constexpr size_t DATA_FRAMES = SUPERFRAME_FRAMES - 1;

/// Blocks of the text message.
static constexpr size_t TEXT_BLOCKS = MESSAGE_SIZE / BLOCK_DATA;

/// Blocks of the header resend.
static constexpr size_t HEADER_BLOCKS = (HEADER_SIZE + BLOCK_DATA - 1)
                                      / BLOCK_DATA;

static_assert((2 * TEXT_BLOCKS) <= DATA_FRAMES, "Text does not fit");
static_assert((2 * HEADER_BLOCKS) <= DATA_FRAMES, "Header does not fit");

SlowDataEncoder::SlowDataEncoder()
{
    reset();
}

SlowDataEncoder::~SlowDataEncoder()
{
}

void SlowDataEncoder::reset()
{
    message.fill(' ');
    header.fill(0x00);
    current.fill(SLOW_DATA_FILL_BYTE);
    superframe = 0;
    frame = 0;
    hasMessage = false;
    hasHeader = false;
}

void SlowDataEncoder::setMessage(const char *text)
{
    message.fill(' ');

    size_t len = strnlen(text, MESSAGE_SIZE);
    memcpy(message.data(), text, len);
    hasMessage = (len > 0);
}

void SlowDataEncoder::setHeader(const Header &header)
{
    memcpy(this->header.data(), header.data(), HEADER_SIZE);
    hasHeader = true;
}

void SlowDataEncoder::next(uint8_t *out)
{
    // A block starts on frames 1, 3, ..., 19
    const size_t half = frame % 2;
    if (half == 0)
        makeBlock(frame / 2);

    for (size_t i = 0; i < DATA_SIZE; i++)
        out[i] = current[(half * DATA_SIZE) + i] ^ SLOW_DATA_SCRAMBLER[i];

    frame++;
    if (frame >= DATA_FRAMES) {
        frame = 0;
        superframe++;
    }
}

void SlowDataEncoder::makeBlock(const size_t block)
{
    bool sendHeader = hasHeader;
    if (hasMessage && hasHeader)
        sendHeader = ((superframe % 2) == 1);

    const bool sendMessage = hasMessage && (sendHeader == false);

    current.fill(SLOW_DATA_FILL_BYTE);

    if (sendMessage && (block < TEXT_BLOCKS)) {
        current[0] = static_cast<uint8_t>(SLOW_DATA_TEXT | block);
        memcpy(&current[1], &message[block * BLOCK_DATA], BLOCK_DATA);
    }

    if (sendHeader && (block < HEADER_BLOCKS)) {
        const size_t pos = block * BLOCK_DATA;
        size_t len = HEADER_SIZE - pos;
        if (len > BLOCK_DATA)
            len = BLOCK_DATA;

        current[0] = static_cast<uint8_t>(SLOW_DATA_HEADER | len);
        memcpy(&current[1], &header[pos], len);
    }
}
