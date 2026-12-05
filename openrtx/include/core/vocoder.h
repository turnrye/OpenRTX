/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VOCODER_H
#define VOCODER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A speech codec a digital mode plays and records voice through: the seam
 * that keeps a mode independent of which codec provides its voice, and of
 * whether one does at all. A mode picks its provider at build time.
 *
 * Only D-STAR uses it so far, with a provider that has no codec: D-STAR
 * runs without voice until a codec is chosen. Codec2 and IMBE are to move
 * onto it, so that the modes share one codec thread.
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
     * Encode a frame of speech.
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
};

/**
 * The D-STAR vocoder of a build without one: every call fails with
 * -ENOTSUP, so the mode sends silence and plays nothing.
 */
extern const struct vocoder_ops dstar_vocoder_none;

#ifdef __cplusplus
}
#endif

#endif /* VOCODER_H */
