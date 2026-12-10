/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_SPEECH_CODEC_H
#define TETRA_SPEECH_CODEC_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <pthread.h>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "core/audio_path.h"

namespace TETRA
{

/**
 * TETRA speech: the frames of the ACELP codec to the speaker, and the
 * microphone to frames. The codec runs in a thread of its own, started with
 * the audio path it works on, and exchanges frames with the operating mode
 * through a queue, as the codecs of the other modes do.
 *
 * The codec is OpenACELP, by Wojciech Kaczmarski SP5WWP.
 */
class Speech
{
public:
    static constexpr size_t FRAME_BITS = 137;    ///< Bits of a speech frame.
    static constexpr size_t FRAME_SAMPLES = 240; ///< 30 ms at 8 kHz.
    static constexpr size_t QUEUE_DEPTH = 12;    ///< Frames the queue holds.

    /**
     * Counters of the decoder, for diagnostics. They wrap.
     */
    struct Stats {
        uint32_t played;    ///< Frames decoded to the speaker.
        uint32_t concealed; ///< Frames lost or late, concealed.
        uint32_t silence;   ///< Frames of silence, the queue filling.
        uint32_t dropped;   ///< Frames refused, the queue full.
    };

    /**
     * Constructor.
     */
    Speech();

    /**
     * Destructor.
     */
    ~Speech();

    /**
     * Start decoding the frames pushed to the speaker.
     *
     * @param path: open audio path to the speaker.
     * @return true if the decoder runs on the path.
     */
    bool startDecode(const pathId path);

    /**
     * Start encoding the microphone to frames to pop.
     *
     * @param path: open audio path from the microphone.
     * @return true if the encoder runs on the path.
     */
    bool startEncode(const pathId path);

    /**
     * Stop the codec and wait for its thread.
     */
    void stop();

    /**
     * @return true while the codec's thread runs.
     */
    bool running() const
    {
        return isRunning;
    }

    /**
     * Give a received frame to the decoder. It never blocks.
     *
     * @param bits: the frame, one bit per element.
     * @param bad: the frame failed its parity check and is to be concealed.
     * @return true if the frame was queued, false if the queue is full.
     */
    bool pushFrame(const uint8_t *bits, const bool bad);

    /**
     * Tell the decoder that the call ended: the frames that wait play even
     * if fewer than it holds back before playing, and none is concealed
     * after them. The next frame pushed starts a new call.
     */
    void finish();

    /**
     * Take an encoded frame, waiting for one.
     *
     * @param bits: the frame, one bit per element.
     * @return true if a frame was taken, false if the encoder stopped.
     */
    bool popFrame(uint8_t *bits);

    /**
     * Take encoded frames without waiting for them: all of them or none.
     *
     * @param bits: the frames one after the other, one bit per element.
     * @param frames: number of frames wanted.
     * @return true if that many were taken.
     */
    bool popFrames(uint8_t *bits, const size_t frames);

    /**
     * @return true when no frame waits in the queue.
     */
    bool queueEmpty();

    /**
     * @return the counters of the decoder.
     */
    const Stats &getStats() const
    {
        return stats;
    }

private:
    /**
     * A frame in the queue.
     */
    struct Frame {
        std::array<uint8_t, FRAME_BITS> bits; ///< One bit per element.
        bool bad;                             ///< To be concealed.
    };

    /**
     * Start the codec's thread.
     *
     * @param path: audio path.
     * @param func: thread function.
     * @return true if the thread runs.
     */
    bool start(const pathId path, void *(*func)(void *));

    /**
     * Take the oldest frame of the queue.
     *
     * @param frame: frame taken.
     * @return true if there was one.
     */
    bool take(Frame &frame);

    /**
     * Add a frame to the queue.
     *
     * @param frame: frame to add.
     * @param replace: when the queue is full, drop its oldest frame.
     * @return true if the frame was added.
     */
    bool add(const Frame &frame, const bool replace);

    /**
     * @return frames waiting in the queue.
     */
    size_t waiting();

    /**
     * Decoder thread.
     */
    static void *decodeFunc(void *arg);

    /**
     * Encoder thread.
     */
    static void *encodeFunc(void *arg);

    static constexpr size_t PREBUFFER = 4;   ///< Frames before playing.
    static constexpr size_t CONCEAL_MAX = 3; ///< Frames concealed in a row.
    static constexpr size_t STREAM_SAMPLES = FRAME_SAMPLES * 2;
    static constexpr uint32_t SAMPLE_RATE = 8000;

    std::array<Frame, QUEUE_DEPTH> queue; ///< Frames waiting.
    Stats stats;                          ///< Decoder counters.
    pthread_t thread;                     ///< Codec thread.
    pthread_attr_t attr;                  ///< Its attributes.
    pthread_mutex_t mutex;                ///< Guards the queue.
    pthread_cond_t wakeup;                ///< A frame was added.
    size_t readPos;                       ///< Oldest frame.
    size_t count;                         ///< Frames in the queue.
    pathId audioPath;                     ///< Path the codec works on.
    std::atomic<bool> isRunning;          ///< The thread runs.
    std::atomic<bool> reqStop;            ///< The thread is asked to end.
    std::atomic<bool> ended;              ///< The call ended.
    bool joinable;                        ///< A thread waits to be joined.
};

} /* TETRA */

#endif /* TETRA_SPEECH_CODEC_H */
