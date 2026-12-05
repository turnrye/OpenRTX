/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 * SPDX-FileCopyrightText: Copyright 2016-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_SLOW_DATA_ENCODER_H
#define DSTAR_SLOW_DATA_ENCODER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DSTAR/Constants.hpp"
#include "protocols/DSTAR/Header.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace DStar
{

/// Bytes of a slow data block: two frames, a mini-header and five bytes.
static constexpr size_t SLOW_DATA_BLOCK_SIZE = 2 * DATA_SIZE;

/**
 * Slow data mini-headers, the high nibble of the first byte of a block
 * (chapter 6). The low nibble is a length or a block number.
 */
enum SlowDataType : uint8_t {
    SLOW_DATA_SIMPLE = 0x30,    ///< Simple data (GPS, D-PRS), n bytes.
    SLOW_DATA_TEXT = 0x40,      ///< Text message, block n of 4.
    SLOW_DATA_HEADER = 0x50,    ///< Radio header resend, n bytes.
    SLOW_DATA_FILLER = 0x60,    ///< No data: 0x66.
    SLOW_DATA_FAST = 0x80,      ///< Fast data, 1 to 15 bytes.
    SLOW_DATA_FAST_HIGH = 0x90, ///< Fast data, 16 to 28 bytes.
    SLOW_DATA_SQUELCH = 0xC0,   ///< Code squelch: 0xC2, the code twice.
    SLOW_DATA_TYPE_MASK = 0xF0, ///< Type bits of a mini-header.
};

/// Byte filling a block without data.
static constexpr uint8_t SLOW_DATA_FILL_BYTE = 0x66;

/**
 * Slow data encoder.
 *
 * The sender puts the data sync in frame 0 of each superframe and calls
 * next() once for each of the frames 1 to 20 after it. Two calls make a
 * block, ten a superframe.
 *
 * With a message and a header, superframes alternate between the message (4
 * blocks) and the header resend (9 blocks, 8 of five bytes and one of one),
 * message first; with only one of them it fills every superframe. The
 * blocks left over carry filler.
 */
class SlowDataEncoder
{
public:
    /**
     * Constructor.
     */
    SlowDataEncoder();

    /**
     * Destructor.
     */
    ~SlowDataEncoder();

    /**
     * Clear message and header and restart at frame 1 of a superframe.
     */
    void reset();

    /**
     * Set the text message, cut to MESSAGE_SIZE characters and space
     * padded; an empty one sends none. It goes out from the next block on.
     *
     * @param text: NUL terminated message.
     */
    void setMessage(const char *text);

    /**
     * Set the radio header to resend, with its CRC.
     *
     * @param header: header.
     */
    void setHeader(const Header &header);

    /**
     * Get the slow data of the next of the frames 1 to 20.
     *
     * @param out: the frame's slow data, whitened.
     */
    void next(uint8_t *out);

private:
    /**
     * Build a block of the current superframe.
     *
     * @param block: block number, 0 to 9.
     */
    void makeBlock(const size_t block);

    std::array<uint8_t, MESSAGE_SIZE> message;         ///< Space padded.
    std::array<uint8_t, HEADER_SIZE> header;           ///< With its CRC.
    std::array<uint8_t, SLOW_DATA_BLOCK_SIZE> current; ///< Block being sent.
    uint32_t superframe;                               ///< Superframes sent.
    uint8_t frame;   ///< Next frame, 0 to 19 for frames 1 to 20.
    bool hasMessage; ///< A message is set.
    bool hasHeader;  ///< A header is set.
};

} /* DStar */

#endif /* DSTAR_SLOW_DATA_ENCODER_H */
