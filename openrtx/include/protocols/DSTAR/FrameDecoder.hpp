/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_FRAME_DECODER_H
#define DSTAR_FRAME_DECODER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DSTAR/Constants.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/DSTAR/Header.hpp"
#include "protocols/DSTAR/SlowDataDecoder.hpp"
#include "protocols/DSTAR/VoiceFrame.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace DStar
{

/// The coded radio header as received: a soft bit per air bit, 0 a sure 0
/// and 255 a sure 1.
using softHeader_t = std::array<uint8_t, HEADER_CODED_BITS>;

/**
 * D-STAR layer 2 decoder: the radio header's FEC and CRC, the superframe
 * position of each voice frame, its voice field's FEC and its slow data.
 * The demodulator before it knows only the syncs.
 *
 * The demodulator holds its lock for seconds after a signal is cut, and the
 * noise it cuts into frames makes slow data blocks of every type. Slow data
 * is taken only from frames whose voice field holds voice, fast data
 * excepted: it holds fast data instead. Fast data counts once the data sync
 * or the end pattern that ends its superframe is received, which noise does
 * not give, and only its blocks after the last voice frame count.
 */
class FrameDecoder
{
public:
    /**
     * Constructor.
     */
    FrameDecoder();

    /**
     * Destructor.
     */
    ~FrameDecoder();

    /**
     * Forget the transmission being received.
     */
    void reset();

    /**
     * Decode a radio header: descramble, deinterleave, Viterbi decode,
     * check the CRC.
     *
     * @param in: coded header received.
     * @param out: header decoded, whether its CRC is valid or not.
     * @return the number of coded bits the Viterbi decoder corrected if the
     * CRC is valid, a negative error code otherwise: -EBADMSG.
     */
    int decodeHeader(const softHeader_t &in, Header &out);

    /**
     * Decode a voice frame: its voice field, its slow data, or the data
     * sync that starts a superframe.
     *
     * @param frame: frame received.
     * @return what its slow data completed; FAST_DATA on the data sync
     * that ends a superframe of fast data.
     */
    SlowDataEvent decodeFrame(const frame_t &frame);

    /**
     * Take the end of the transmission, which ends its last superframe.
     *
     * @return FAST_DATA if that superframe carried fast data, NONE
     * otherwise.
     */
    SlowDataEvent decodeEnd();

    /**
     * Tell whether the last frame carried the data sync.
     *
     * @return true for frame 0 of a superframe.
     */
    bool syncFrame() const
    {
        return lastSync;
    }

    /**
     * Get the voice field of the last frame, its FEC applied.
     *
     * @return the voice frame.
     */
    const VoiceFrame &voice() const
    {
        return voiceFrame;
    }

    /**
     * Tell whether the frames carry fast data instead of voice: one of the
     * last two superframes ended was fast data.
     *
     * @return true for fast data.
     */
    bool fastData() const
    {
        return fastLast || fastBefore;
    }

    /**
     * Get the slow data received.
     *
     * @return the slow data decoder.
     */
    const SlowDataDecoder &slowData() const
    {
        return slow;
    }

private:
    /**
     * End the superframe: it was fast data if enough fast data blocks came
     * since its last voice frame.
     *
     * @param received: a data sync or the end pattern was received.
     * @return FAST_DATA for a superframe of fast data, NONE otherwise.
     */
    SlowDataEvent endSuperframe(const bool received);

    /// Bits of the data sync that may be wrong.
    static constexpr uint8_t SYNC_ERRORS = 2;

    /// Bits the FEC corrected in a voice field that holds voice: the most
    /// the voice gate plays. A noise frame or a fast data frame has more in
    /// all but about one in ten thousand.
    static constexpr uint8_t VOICE_ERRORS = 2;

    /// Fast data blocks that make a superframe of fast data: fast data puts
    /// a mini-header in nine of its ten blocks (chapter 7), noise in about
    /// one block in nine.
    static constexpr uint8_t FAST_BLOCKS = 3;

    SlowDataDecoder slow;  ///< Slow data of the transmission.
    VoiceFrame voiceFrame; ///< Voice field of the last frame.
    uint8_t frameIndex;    ///< Position of the next frame.
    uint8_t fastBlocks;    ///< Fast data blocks since the last voice frame.
    bool fastLast;         ///< The last superframe ended was fast data.
    bool fastBefore;       ///< The one before it was.
    bool lastSync;         ///< The last frame carried the data sync.
};

} /* DStar */

#endif /* DSTAR_FRAME_DECODER_H */
