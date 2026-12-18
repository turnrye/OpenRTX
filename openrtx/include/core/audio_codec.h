/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef AUDIO_CODEC_H
#define AUDIO_CODEC_H

#include "core/audio_path.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Initialise audio codec manager, allocating data buffers.
 *
 * This function allows recursive calls. However the number of times this
 * function is called must be balanced by an equal number of calls to the
 * terminate() function.
 */
void codec_init();

/**
 * Shutdown audio codec manager and deallocate data buffers.
 */
void codec_terminate();

/**
 * Start encoding of audio data from a given audio source.
 * Only an encoding or decoding operation at a time is possible: in case there
 * is already an operation in progress, this function returns false.
 *
 * @param path: audio path for encoding source.
 * @return true on success, false on failure.
 */
bool codec_startEncode(const pathId path);

/**
 * Start dencoding of audio data sending the uncompressed samples to a given
 * audio destination.
 * Only an encoding or decoding operation at a time is possible: in case there
 * is already an operation in progress, this function returns false.
 *
 * @param path: audio path for decoded audio.
 * @param gain: integer gain applied to the decoded samples, saturating; 1 for
 * none.
 * @return true on success, false on failure.
 */
bool codec_startDecode(const pathId path, const uint8_t gain);

/**
 * Stop an ongoing encoding or decoding operation.
 *
 * @param path: audio path on which the encoding or decoding operation was
 * started.
 */
void codec_stop(const pathId path);

/**
 * Let a Codec 2 provider on a coprocessor (vocoder_provider(VOCODER_CODEC2),
 * a target's CONFIG_VOCODER_CODEC2) run the next sessions instead of the
 * MCU's Codec 2 thread: each start tries it first and falls back to the
 * MCU when its init() fails (no coprocessor firmware, no codec there).
 * The MCU's Codec 2 state and thread are then never created. A mode that
 * owns its audio (M17) turns this on while it runs; off by default, and a
 * no-op on a target without a provider.
 *
 * @param on: true to prefer the provider.
 */
void codec_preferProvider(const bool on);

/**
 * Keep the next sessions on the MCU's Codec 2 whatever a mode prefers, for
 * testing the provider against the MCU's codec on the same build. Off by
 * default; a session already running keeps its codec until it ends.
 *
 * @param block: true to bypass the provider.
 */
void codec_blockProvider(const bool block);

/**
 * @return true if codec_blockProvider() bypasses the provider.
 */
bool codec_providerBlocked();

/**
 * What the codec thread did since boot, for diagnostics.
 */
struct codecDiag {
    uint16_t starts;      ///< Threads started
    uint16_t threadFails; ///< Threads that could not be created
    uint16_t refused;     ///< Starts refused: a higher priority path runs
    uint16_t streamFails; ///< Threads ended: their audio stream did not start
    int16_t streamErr;    ///< The last such stream's error
    uint16_t memFails;    ///< Threads ended: no memory for Codec 2
    uint16_t exits;       ///< Threads ended on their own (path or stream)
    uint16_t stops;       ///< Threads stopped by a caller
    uint16_t provStarts;  ///< Sessions run by the provider (preferProvider)
    uint16_t provFails;   ///< Provider starts that failed: the MCU ran them
    int16_t provErr;      ///< The last such failure's error
};

/**
 * Get the codec thread's counters.
 *
 * @param out: where to copy them.
 */
void codec_getDiag(struct codecDiag *out);

/**
 * Get current oprational status of the codec thread.
 *
 * @return true if the codec thread is active.
 */
bool codec_running();

/**
 * Check if the codec has no frames queued for a given audio path.
 *
 * @param path: audio path on which the operation was started.
 * @return true if the codec is not running on that path or its queue is empty.
 */
bool codec_queueEmpty(const pathId path);

/**
 * Get a compressed audio frame from the internal queue. Each frame is composed
 * of 8 bytes.
 *
 * @param frame: pointer to a destination buffer where to put the encoded frame.
 * @param blocking: if true the execution flow will be blocked whenever the
 * internal buffer is empty and resumed as soon as an encoded frame is available.
 * @return zero on success, -EAGAIN if the queue is empty and the function is
 * nonblocking or -EPERM if there is no encoding operation ongoing.
 */
int codec_popFrame(uint8_t *frame, const bool blocking);

/**
 * Push a a compressed audio frame to the internal queue for decoding.
 * Each frame is composed of 8 bytes.
 *
 * @param frame: frame to be pushed to the queue.
 * @param blocking: if true the execution flow will be blocked whenever the
 * internal buffer is full and resumed as soon as space for an encoded frame is
 * available.
 * @return zero on success, -EAGAIN if the queue is full and the function is
 * nonblocking or -EPERM if there is no decoding operation ongoing.
 */
int codec_pushFrame(const uint8_t *frame, const bool blocking);

#ifdef __cplusplus
}
#endif

#endif
