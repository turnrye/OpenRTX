/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/dsp_kernels.h"

static float firF32(const float *hist, const float *taps, const size_t len)
{
    float acc = 0.0f;

    for (size_t i = 0; i < len; i++)
        acc += hist[i] * taps[i];

    return acc;
}

static int32_t correlateS16(const int16_t *buf, const size_t bufLen,
                            const size_t start, const size_t stride,
                            const int8_t *pattern, const size_t len)
{
    int32_t acc = 0;
    size_t pos = start;

    for (size_t i = 0; i < len; i++) {
        acc += (int32_t)pattern[i] * (int32_t)buf[pos % bufLen];
        pos += stride;
    }

    return acc;
}

const struct dspKernels dspKernels = {
    .firF32 = firF32,
    .correlateS16 = correlateS16,
};
