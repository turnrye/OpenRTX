/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_IMBECONCEALMENT_H
#define P25_IMBECONCEALMENT_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * Frame repeat and muting for received IMBE voice, per TIA-102.BABA-A.
 *
 * For every 20 ms frame the receiver takes the number of bits the FEC
 * corrected in each of the seven codewords (the error measures of
 * BABA-A 7.6) and the frame's pitch code b0, and decides to play the
 * frame, to repeat the previous one, or to mute:
 *
 * - the error rate is tracked as e_R = 0.95 e_R + 0.000365 e_T, where e_T
 *   is the frame's total of corrected bits (BABA-A 7.6);
 * - a frame is repeated when its b0 is not a valid pitch (above 207), or
 *   when e_0 >= 2 and e_T >= 10 + 40 e_R (BABA-A 7.7);
 * - audio is muted while e_R > 0.0875, about twelve corrected bits per
 *   frame sustained (BABA-A 7.8).
 *
 * BABA-A puts no limit on consecutive repeats. Like mbelib
 * (mbe_processImbe4400Dataf, which mutes after more than three repeats in
 * a row), a run of more than MAX_REPEATS repeats is muted here too, so a
 * burst too short to raise e_R does not freeze one frame into a drone.
 *
 * The class only decides: it holds no audio and calls nothing, so it can
 * run in the rtx thread and be tested on the host.
 */
class ImbeConcealment
{
public:
    static constexpr size_t CODEWORDS = 7;    ///< Golay x4, Hamming x3.
    static constexpr size_t FRAME_BYTES = 11; ///< 88 bits, u0 MSB first.
    static constexpr uint8_t MAX_REPEATS = 3; ///< Repeats in a row allowed.
    static constexpr uint32_t RATE_ONE = 1U << 16; ///< e_R of 1.0.

    /**
     * What to do with a received frame.
     */
    enum class Action : uint8_t {
        PLAY,   ///< Play the frame.
        REPEAT, ///< Play the last played frame again.
        MUTE,   ///< Play silence.
    };

    /**
     * Constructor.
     */
    ImbeConcealment();

    /**
     * Destructor.
     */
    ~ImbeConcealment();

    /**
     * Start over for a new call: clear the error rate and forget the
     * previous frame.
     */
    void reset();

    /**
     * Decide what to do with one received frame.
     *
     * @param frame: the FEC-decoded frame, FRAME_BYTES long, u0 to u7 MSB
     *               first.
     * @param errors: bits corrected in each codeword, CODEWORDS entries, c0
     *                first.
     * @return the action for this frame.
     */
    Action update(const uint8_t *frame, const uint8_t *errors);

    /**
     * @return the error rate e_R, in units of RATE_ONE.
     */
    uint32_t errorRate() const
    {
        return rate;
    }

    /**
     * @return the number of frames in a row that were not played.
     */
    uint8_t repeats() const
    {
        return repeatCount;
    }

private:
    /**
     * Extract the pitch code b0 of a frame: its six MSBs open u0, its two
     * LSBs sit in u7 just before the sync bit (BABA-A 7.1).
     */
    static uint8_t pitchCode(const uint8_t *frame);

    static constexpr uint8_t PITCH_MAX = 207;     ///< Highest valid b0.
    static constexpr uint32_t RATE_DECAY = 62259; ///< 0.95 of RATE_ONE.
    static constexpr uint32_t RATE_PER_BIT = 24;  ///< 0.000365 of RATE_ONE.
    static constexpr uint32_t MUTE_RATE = 5734;   ///< 0.0875 of RATE_ONE.
    static constexpr uint8_t REPEAT_E0 = 2;       ///< Minimum e_0 to repeat.
    static constexpr uint32_t REPEAT_BASE = 10;   ///< e_T threshold at e_R 0.
    static constexpr uint32_t REPEAT_SLOPE = 40;  ///< e_T threshold per e_R.

    uint32_t rate;       ///< Error rate e_R, in units of RATE_ONE.
    uint8_t repeatCount; ///< Frames in a row not played.
    bool havePrevious;   ///< A played frame exists to repeat.
};

} // namespace P25

#endif // P25_IMBECONCEALMENT_H
