/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_MODEM_AUDIO_CODEC_H
#define P25_MODEM_AUDIO_CODEC_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>
#include <cstddef>
#include "core/audio_path.h"

namespace P25
{

/**
 * IMBE audio codec glue, the P25 counterpart of core/audio_codec: a thread
 * encodes microphone audio into 20 ms IMBE frames (11 bytes) or decodes
 * IMBE frames into speaker audio, exchanging frames with the operating mode
 * through a small queue. One codec runs at a time, on one audio path.
 */
class AudioCodec
{
public:
    static constexpr size_t FRAME_BYTES = 11; ///< One 88-bit IMBE frame
    static constexpr size_t QUEUE_DEPTH = 10; ///< Frames the queue holds.
    ///< The depth absorbs scheduling jitter between the 20 ms codec thread
    ///< and the baseband-paced consumer, shared by both directions. Bench
    ///< tuning on the CS7000 family found 9 the minimum clean value (4
    ///< fails TX outright, 8 pops on RX); 10 keeps one frame of margin
    ///< while holding a third less memory than 16.

    /**
     * Initialise the codec, to be called before any other function.
     */
    static void init();

    /**
     * Shut down the codec, stopping the running thread if any.
     */
    static void terminate();

    /**
     * Start encoding audio from a microphone path into IMBE frames.
     *
     * @param path: audio path, must be open.
     * @return true on success.
     */
    static bool startEncode(const pathId path);

    /**
     * Start decoding IMBE frames to a speaker path.
     *
     * @param path: audio path, must be open.
     * @return true on success.
     */
    static bool startDecode(const pathId path);

    /**
     * Stop the codec, if running on the given path.
     *
     * @param path: audio path the codec was started on.
     */
    static void stop(const pathId path);

    /**
     * @return true if the codec thread is running.
     */
    static bool running();

    /**
     * Check if the codec has no frames queued for a given audio path.
     *
     * @param path: audio path on which the operation was started.
     * @return true if the codec is not running on that path or its queue
     *         is empty.
     */
    static bool queueEmpty(const pathId path);

    /**
     * Get an encoded IMBE frame.
     *
     * @param frame: destination, FRAME_BYTES.
     * @param blocking: wait for a frame when the queue is empty.
     * @return 0 on success, -EAGAIN if no frame is available and not
     * blocking, -EPERM if the codec is not running.
     */
    static int popFrame(uint8_t *frame, const bool blocking);

    /**
     * Queue an IMBE frame for decoding.
     *
     * @param frame: FRAME_BYTES.
     * @param blocking: wait for space when the queue is full.
     * @return 0 on success, -EAGAIN if the queue is full and not blocking,
     * -EPERM if the codec is not running.
     */
    /**
     * Get a compressed audio frame into the internal queue.
     * The gain, in percent, scales the decoded audio: values below
     * 100 fade the frame down without stopping the stream, which
     * avoids speaker pops on erased frames.
     */
    static int pushFrame(const uint8_t *frame, const bool blocking,
                         const uint8_t gainPercent = 100);

    /**
     * Counters of the decode side since boot, for bench diagnostics.
     */
    struct Stats {
        uint32_t pushed;     ///< Frames queued by the operating mode.
        uint32_t pushFull;   ///< Frames refused, the queue being full.
        uint32_t played;     ///< Frames decoded to the speaker.
        uint32_t silence;    ///< Silent buffers played, the queue being empty.
        uint32_t syncFail;   ///< Output stream syncs that failed.
        uint32_t starts;     ///< Decode threads started.
        uint32_t exitPath;   ///< Decode threads ended by a closed path.
        uint32_t exitBuffer; ///< Decode threads ended without a buffer.
    };

    /**
     * Read the decode counters.
     *
     * @param stats: counters, filled in.
     */
    static void getStats(Stats &stats);
};

} /* P25 */

#endif /* P25_MODEM_AUDIO_CODEC_H */
