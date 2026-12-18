/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_VOICE_GATE_H
#define DSTAR_VOICE_GATE_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>

namespace DStar
{

/**
 * Decide, frame by frame, whether the voice received is played. The
 * demodulator holds its lock for seconds after a signal goes without an end,
 * cutting noise into frames, and the voice field's Golay words correct more
 * than half of the noise words: speech of random parameters, which the
 * decoder plays as loud as speech. The bits each frame's FEC corrects tell a
 * signal from noise within a frame. With a signal they are few even when it
 * is weak; with noise they are three or more in nearly every word, as noise
 * words lie at the code's covering radius.
 *
 * A frame is played while its FEC corrected at most PLAY_ERRORS bits. A
 * frame with more is concealed: in its place the decoder gets a lost frame,
 * so it repeats the frame before and then mutes. Playing resumes on a frame
 * with at most RESUME_ERRORS. After HOLD_FRAMES without playing, the voice
 * stops, and it starts again only on RESUME_FRAMES of those in a row.
 */
class VoiceGate
{
public:
    /**
     * What to do with a frame.
     */
    enum class Action : uint8_t {
        PLAY,    ///< Play the frame.
        CONCEAL, ///< Play a lost frame in its place.
        STOP,    ///< Play nothing: the voice is stopped.
    };

    /**
     * Constructor.
     */
    VoiceGate();

    /**
     * Destructor.
     */
    ~VoiceGate();

    /**
     * Stop the voice, for a new transmission: it starts on frames clean
     * enough to start it.
     */
    void reset();

    /**
     * Decide on a frame.
     *
     * @param bitErrors: the bits the frame's FEC corrected, as
     * VoiceFrame::bitErrors() gives them.
     * @return what to do with the frame.
     */
    Action update(const uint8_t bitErrors);

    /// Frames without playing before the voice stops: 200 ms, the codec
    /// queue's depth, so that only lost frames are queued when it stops.
    static constexpr uint8_t HOLD_FRAMES = 10;

private:
    /// Bits corrected in a frame played while playing.
    static constexpr uint8_t PLAY_ERRORS = 2;

    /// Bits corrected in a frame that resumes playing.
    static constexpr uint8_t RESUME_ERRORS = 1;

    /// Frames in a row that start the voice once stopped.
    static constexpr uint8_t RESUME_FRAMES = 2;

    uint8_t silent; ///< Frames since the last played, to HOLD_FRAMES.
    uint8_t clean;  ///< Frames in a row with at most RESUME_ERRORS.
    bool playing;   ///< The last frame was played.
};

} /* DStar */

#endif /* DSTAR_VOICE_GATE_H */
