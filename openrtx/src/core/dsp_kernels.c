/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/dsp_kernels.h"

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
    .correlateS16 = correlateS16,
};
