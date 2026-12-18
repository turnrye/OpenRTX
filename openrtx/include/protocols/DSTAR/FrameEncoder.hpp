/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_FRAME_ENCODER_H
#define DSTAR_FRAME_ENCODER_H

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

/// The radio header after its FEC, as it goes on the air.
using codedHeader_t = std::array<uint8_t, HEADER_CODED_SIZE>;

/// A voice frame as it goes on the air: voice, then slow data or sync.
using frame_t = std::array<uint8_t, FRAME_SIZE>;

/**
 * D-STAR layer 2 encoder: the radio header with its FEC, then the voice
 * frames, each carrying the data sync or the next slow data.
 */
class FrameEncoder
{
public:
    /**
     * Constructor.
     */
    FrameEncoder();

    /**
     * Destructor.
     */
    ~FrameEncoder();

    /**
     * Forget the message and restart before the header.
     */
    void reset();

    /**
     * Set the text message carried in the slow data.
     *
     * @param text: NUL terminated message, MESSAGE_SIZE characters at most.
     */
    void setMessage(const char *text);

    /**
     * Encode the radio header, which starts a transmission: the frames
     * after it start a superframe and resend the header in the slow data.
     *
     * @param header: header, with its CRC.
     * @param out: coded header.
     */
    void encodeHeader(const Header &header, codedHeader_t &out);

    /**
     * Encode the next voice frame.
     *
     * @param voice: VOICE_SIZE bytes of AMBE.
     * @param out: frame.
     */
    void encodeFrame(const uint8_t *voice, frame_t &out);

private:
    SlowDataEncoder slowData; ///< Slow data of the transmission.
    uint8_t frameIndex;       ///< Next frame in its superframe.
};

} /* DStar */

#endif /* DSTAR_FRAME_ENCODER_H */
