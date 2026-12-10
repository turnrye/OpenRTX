/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSP_KERNELS_H
#define DSP_KERNELS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The inner loops of the signal path, behind a function table so that a
 * target can provide versions tuned for its core without the callers
 * knowing. Every kernel accumulates in the order its description gives:
 * an optimised version must keep that order, or it changes the results of
 * the floating point ones.
 */
struct dspKernels {
    /**
     * Dot product of a filter history and its taps, accumulated from the
     * first element to the last.
     *
     * @param hist: filter history, newest sample first.
     * @param taps: filter taps.
     * @param len: number of taps.
     * @return the filter output.
     */
    float (*firF32)(const float *hist, const float *taps, size_t len);

    /**
     * Correlation of a circular buffer of samples with a pattern of
     * symbols, one sample every stride, accumulated from the first symbol
     * of the pattern to the last.
     *
     * @param buf: circular sample buffer.
     * @param bufLen: length of the buffer, in samples.
     * @param start: buffer index of the sample matching the first symbol.
     * @param stride: distance between two symbols, in samples, shorter than
     * the buffer.
     * @param pattern: pattern symbols.
     * @param len: number of symbols in the pattern.
     * @return the correlation.
     */
    int32_t (*correlateS16)(const int16_t *buf, size_t bufLen, size_t start,
                            size_t stride, const int8_t *pattern, size_t len);
};

/**
 * The kernels of this build. Portable C on every target for now: CMSIS-DSP
 * is not part of the tree.
 */
extern const struct dspKernels dspKernels;

#ifdef __cplusplus
}
#endif

#endif // DSP_KERNELS_H
