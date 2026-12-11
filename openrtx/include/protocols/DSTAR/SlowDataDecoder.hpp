/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 * SPDX-FileCopyrightText: Copyright 2016-2025 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_SLOW_DATA_DECODER_H
#define DSTAR_SLOW_DATA_DECODER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DSTAR/Constants.hpp"
#include "protocols/DSTAR/Header.hpp"
#include "protocols/DSTAR/SlowDataEncoder.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace DStar
{

/**
 * What a slow data block completed.
 */
enum class SlowDataEvent : uint8_t {
    NONE,         ///< Nothing new.
    TEXT,         ///< A whole text message.
    HEADER,       ///< A header resend with a valid CRC.
    CODE_SQUELCH, ///< A code squelch block.
    FAST_DATA,    ///< Fast data: its frames carry no voice.
    SIMPLE_DATA,  ///< A simple data block (GPS, D-PRS), not decoded yet.
};

/**
 * Slow data decoder.
 *
 * The receiver calls sync() on the data sync of frame 0 of a superframe, and
 * push() for each frame after it. The last text message, header resend and
 * code squelch stay until reset().
 */
class SlowDataDecoder
{
public:
    /**
     * Constructor.
     */
    SlowDataDecoder();

    /**
     * Destructor.
     */
    ~SlowDataDecoder();

    /**
     * Forget everything received.
     */
    void reset();

    /**
     * Tell the decoder of a data sync: the next frame starts a block.
     */
    void sync();

    /**
     * Take the slow data of a frame.
     *
     * Slow data has no FEC, and the bytes of noise make blocks of every
     * type. A block other than fast data rides on voice frames, so one from
     * a frame whose voice field held no voice is taken as noise and
     * dropped. Fast data takes the voice field of its frames, so its blocks
     * are taken whatever that field holds.
     *
     * @param in: the frame's DATA_SIZE bytes of slow data, still whitened.
     * @param voice: the frame's voice field held voice, by its FEC.
     * @return what the block it completes held.
     */
    SlowDataEvent push(const uint8_t *in, const bool voice);

    /**
     * Get the last whole text message.
     *
     * @return the NUL terminated message without its padding, empty for
     * none.
     */
    const char *message() const
    {
        return text.data();
    }

    /**
     * Get the last header resend with a valid CRC.
     *
     * @param out: header given, untouched if none came.
     * @return true if one came.
     */
    bool header(Header &out) const;

    /**
     * Get the last code squelch received.
     *
     * @return the code, 0 for none.
     */
    uint8_t codeSquelch() const
    {
        return squelchCode;
    }

private:
    /**
     * Decode a whole block.
     *
     * @return what it held.
     */
    SlowDataEvent decodeBlock();

    /**
     * Add a block of the text message.
     *
     * @return TEXT if it completes the message.
     */
    SlowDataEvent decodeText();

    /**
     * Add a block of the header resend.
     *
     * @return HEADER if it completes a header with a valid CRC.
     */
    SlowDataEvent decodeHeader();

    std::array<uint8_t, SLOW_DATA_BLOCK_SIZE> block; ///< Block received.
    std::array<char, MESSAGE_SIZE> textParts;        ///< Message so far.
    std::array<char, MESSAGE_SIZE + 1> text;         ///< Last message.
    std::array<uint8_t, HEADER_SIZE> headerParts;    ///< Header so far.
    Header lastHeader;                               ///< Last header.
    uint8_t blockBytes;  ///< Bytes of the block received.
    uint8_t textBlocks;  ///< Bit n: message block n received.
    uint8_t headerBytes; ///< Header bytes received.
    uint8_t squelchCode; ///< Last code squelch, 0 for none.
    bool headerValid;    ///< lastHeader holds a header.
    bool blockVoice;     ///< The frames of the block held voice.
};

} /* DStar */

#endif /* DSTAR_SLOW_DATA_DECODER_H */
