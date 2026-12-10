/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/dsp_kernels.h"

static float firF32(const float *hist, const float *taps, const size_t len)
{
    float acc = 0.0f;
    size_t i;

    // Unrolled by four, the order of the sum kept
    for (i = 0; (i + 4) <= len; i += 4) {
        acc += hist[i] * taps[i];
        acc += hist[i + 1] * taps[i + 1];
        acc += hist[i + 2] * taps[i + 2];
        acc += hist[i + 3] * taps[i + 3];
    }

    for (; i < len; i++)
        acc += hist[i] * taps[i];

    return acc;
}

static int32_t correlateS16(const int16_t *buf, const size_t bufLen,
                            const size_t start, const size_t stride,
                            const int8_t *pattern, const size_t len)
{
    int32_t acc = 0;
    size_t pos = start % bufLen;

    // The stride is shorter than the buffer: wrap without dividing
    for (size_t i = 0; i < len; i++) {
        acc += (int32_t)pattern[i] * (int32_t)buf[pos];
        pos += stride;
        if (pos >= bufLen)
            pos -= bufLen;
    }

    return acc;
}

const struct dspKernels dspKernels = {
    .firF32 = firF32,
    .correlateS16 = correlateS16,
};
