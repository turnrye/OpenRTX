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
 * position of each voice frame and its slow data. The demodulator before it
 * knows only the syncs.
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
     * Decode a voice frame: its slow data, or the data sync that starts a
     * superframe.
     *
     * @param frame: frame received.
     * @return what its slow data completed.
     */
    SlowDataEvent decodeFrame(const frame_t &frame);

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
     * Tell whether the frames carry fast data instead of voice: a fast
     * data block came in this superframe or the one before.
     *
     * @return true for fast data.
     */
    bool fastData() const
    {
        return (fastBlocks != 0) || (fastBlocksBefore != 0);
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
    /// Bits of the data sync that may be wrong.
    static constexpr uint8_t SYNC_ERRORS = 2;

    SlowDataDecoder slow;     ///< Slow data of the transmission.
    uint8_t frameIndex;       ///< Position of the next frame.
    uint8_t fastBlocks;       ///< Fast data blocks in this superframe.
    uint8_t fastBlocksBefore; ///< Fast data blocks in the one before.
    bool lastSync;            ///< The last frame carried the data sync.
};

} /* DStar */

#endif /* DSTAR_FRAME_DECODER_H */
