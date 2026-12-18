/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VOCODER_H
#define VOCODER_H

#include "core/audio_path.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Samples of a speech frame: 20 ms at 8 kHz, the frame of every codec the
 * codec thread runs.
 */
#define VOCODER_FRAME_SAMPLES 160

/**
 * Bytes of the largest coded frame the codec thread queues: an IMBE frame.
 */
#define VOCODER_MAX_FRAME_BYTES 11

/**
 * Frames the codec thread queues. The depth absorbs scheduling jitter
 * between the 20 ms codec thread and the baseband-paced operating mode,
 * shared by both directions. Bench tuning of P25 on the CS7000 family found
 * 9 the minimum clean value (4 fails TX outright, 8 pops on RX); 10 keeps
 * one frame of margin while holding a third less memory than 16.
 */
#define VOCODER_QUEUE_DEPTH 10

/**
 * A speech codec a digital mode plays and records voice through: the seam
 * that keeps a mode independent of which codec provides its voice, and of
 * whether one does at all. A mode picks its provider at build time.
 *
 * The codec thread below runs a provider for the mode: it decodes the frames
 * the mode queues to a speaker path, or encodes a microphone path into
 * frames the mode takes. The provider owns its state, set up by init() and
 * released by terminate(); the thread calls encode() or decode() once per
 * frame.
 */
struct vocoder_ops {
    const char *name; ///< Codec name, for a debug readout.

    /**
     * Get the codec ready.
     *
     * @return 0 on success, a negative error code otherwise.
     */
    int (*init)(void);

    /**
     * Release what init() took.
     */
    void (*terminate)(void);

    /**
     * Encode a frame of speech; NULL for a codec that only decodes.
     *
     * @param pcm: pcmSamples samples at 8 kHz.
     * @param frame: frameBytes bytes of coded speech.
     * @return 0 on success, a negative error code otherwise.
     */
    int (*encode)(const int16_t *pcm, uint8_t *frame);

    /**
     * Decode a frame of speech.
     *
     * @param frame: frameBytes bytes of coded speech.
     * @param pcm: pcmSamples samples at 8 kHz.
     * @return 0 on success, a negative error code otherwise.
     */
    int (*decode)(const uint8_t *frame, int16_t *pcm);

    size_t frameBytes; ///< Bytes of a coded frame.
    size_t pcmSamples; ///< Samples of speech in a frame, at 8 kHz.

    /**
     * Forget the frames decoded before, for a new stream: a decoder that
     * conceals a lost frame by repeating the one before must not repeat a
     * frame of an earlier stream. NULL for a codec without that memory.
     */
    void (*reset)(void);

    /**
     * The hooks below are for a codec that plays and records by itself, as
     * a coprocessor wired to the speaker and the microphone does: while
     * routeStart() holds, the codec thread opens no audio stream and runs
     * neither encode() nor decode(), it hands the codec the frames to play,
     * or takes the frames it recorded. NULL for a codec on samples only;
     * either routeStart() and routeStop() or none.
     */

    /**
     * Route a direction to the codec's own audio, the path being open.
     *
     * @param path: the audio path the codec thread was started on.
     * @param encode: true to record from the microphone, false to play.
     * @return 0 when routed; -ENOTSUP when the codec cannot route now (the
     * thread then runs encode() or decode() on the path's stream); another
     * negative error code ends the thread.
     */
    int (*routeStart)(pathId path, bool encode);

    /**
     * Play a frame, routed for playing; the codec paces the speaker.
     *
     * @param frame: frameBytes bytes of coded speech.
     * @param gainPercent: as vocoder_pushFrame() takes it, at the codec's
     * discretion.
     * @return 0 on success, a negative error code otherwise.
     */
    int (*routePlay)(const uint8_t *frame, uint8_t gainPercent);

    /**
     * Take the next frame recorded, routed for recording, without waiting.
     *
     * @param frame: frameBytes bytes of coded speech.
     * @return 0 on success, -EAGAIN if none is ready yet.
     */
    int (*routeRecord)(uint8_t *frame);

    /**
     * End a route routeStart() set up.
     */
    void (*routeStop)(void);
};

/**
 * The D-STAR vocoder of a build with CONFIG_DSTAR_VOICE: the AMBE 3600x2400
 * decoder of mbelib-fx. It decodes only: its encode is NULL.
 */
extern const struct vocoder_ops dstar_vocoder_ambe;

/**
 * Codecs of the digital voice modes, as vocoder_provider() takes them.
 */
enum vocoderCodec {
    VOCODER_IMBE = 0,       ///< IMBE 7200x4400, P25 Phase 1: 11-byte frames
    VOCODER_AMBE_DSTAR = 1, ///< AMBE 3600x2400, D-STAR: 9-byte frames
    VOCODER_AMBE2 = 2,      ///< AMBE+2 3600x2450, DMR: 9-byte frames
    VOCODER_CODEC2 = 3,     ///< Codec 2 3200, M17: 8-byte frames
};

/**
 * Get the provider of a codec on this radio. A target names the vocoder_ops
 * of each codec it has, wherever it runs (on the MCU, on a coprocessor), in
 * CONFIG_VOCODER_IMBE, CONFIG_VOCODER_AMBE_DSTAR and CONFIG_VOCODER_AMBE2;
 * a codec it does not name has none, and the modes using it then run
 * without voice: they still receive and send their calls' identities,
 * headers and data. CONFIG_VOCODER_CODEC2 differs: M17's Codec 2 runs on
 * the MCU by default (audio_codec.h), and a provider named there, on a
 * coprocessor, takes over from it whenever its init() succeeds.
 *
 * @param codec: the codec.
 * @return its provider, or NULL if the radio has none.
 */
const struct vocoder_ops *vocoder_provider(const enum vocoderCodec codec);

/**
 * Counters of the codec thread since boot, for bench diagnostics.
 */
struct vocoderStats {
    uint32_t pushed;     ///< Frames queued by the operating mode.
    uint32_t pushFull;   ///< Frames refused, the queue being full.
    uint32_t played;     ///< Frames decoded to the speaker.
    uint32_t silence;    ///< Silent buffers played, the queue being empty.
    uint32_t syncFail;   ///< Output stream syncs that failed.
    uint32_t starts;     ///< Decode threads started.
    uint32_t exitPath;   ///< Decode threads ended by a closed path.
    uint32_t exitBuffer; ///< Decode threads ended without a buffer.
    uint32_t encoded;    ///< Frames encoded from the microphone.
    uint32_t overruns;   ///< Frames encoded and lost, the queue being full.
};

/**
 * Set up the codec thread for a codec, to be called before any other
 * function below and balanced by one vocoder_terminate(). One codec is set
 * up at a time: the operating mode in use sets up its own.
 *
 * @param ops: the codec, its frames VOCODER_FRAME_SAMPLES long and at most
 * VOCODER_MAX_FRAME_BYTES; NULL, a codec the radio does not have.
 * @return 0 on success, -ENOTSUP without a codec, or the error of the
 * codec's init(). After a failure only vocoder_terminate() may be called.
 */
int vocoder_init(const struct vocoder_ops *ops);

/**
 * Release the codec thread: stop it, if running, and release the codec.
 */
void vocoder_terminate(void);

/**
 * Start encoding audio from a microphone path.
 *
 * @param path: audio path, must be open.
 * @return 0 on success, -ENOTSUP for a codec that does not encode, -EINVAL
 * for a path not open, -EBUSY if a path of higher priority holds the codec,
 * -EAGAIN if the thread could not start.
 */
int vocoder_startEncode(const pathId path);

/**
 * Start decoding frames to a speaker path, the codec reset: a new stream.
 *
 * @param path: audio path, must be open.
 * @return 0 on success, -EINVAL for a path not open, -EBUSY if a path of
 * higher priority holds the codec, -EAGAIN if the thread could not start.
 */
int vocoder_startDecode(const pathId path);

/**
 * Stop the codec, if running on the given path.
 *
 * @param path: audio path the codec was started on.
 */
void vocoder_stop(const pathId path);

/**
 * Get the state of the codec thread.
 *
 * @return true if the codec thread is running.
 */
bool vocoder_running(void);

/**
 * Check if the codec has no frames queued for a given audio path.
 *
 * @param path: audio path on which the operation was started.
 * @return true if the codec is not running on that path or its queue is
 * empty.
 */
bool vocoder_queueEmpty(const pathId path);

/**
 * Get an encoded frame.
 *
 * @param frame: destination, the codec's frameBytes.
 * @param blocking: wait for a frame when the queue is empty.
 * @return 0 on success, -EAGAIN if no frame is available and not blocking,
 * -EPERM if the codec is not running.
 */
int vocoder_popFrame(uint8_t *frame, const bool blocking);

/**
 * Queue a frame for decoding. The gain, in percent, scales the decoded
 * audio: values below 100 fade the frame down without stopping the stream,
 * which avoids speaker pops on erased frames; at 0 the frame is still
 * decoded, so that the codec follows the stream, and played as silence.
 *
 * @param frame: the codec's frameBytes.
 * @param blocking: wait for space when the queue is full.
 * @param gainPercent: output scaling of the decoded frame, 0 to 100.
 * @return 0 on success, -EAGAIN if the queue is full and not blocking,
 * -EPERM if the codec is not running.
 */
int vocoder_pushFrame(const uint8_t *frame, const bool blocking,
                      const uint8_t gainPercent);

/**
 * Read the decode counters.
 *
 * @param stats: counters, filled in.
 */
void vocoder_getStats(struct vocoderStats *stats);

#ifdef __cplusplus
}
#endif

#endif /* VOCODER_H */
