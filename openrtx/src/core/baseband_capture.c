/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/baseband_capture.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static int16_t *capture; // Samples recorded, NULL when there is no recording
static size_t wantedLen; // Length asked for
static size_t recorded;  // Samples recorded so far
static uint32_t inRate;  // Sample rate of the baseband received now
static uint32_t capRate; // Sample rate of the samples recorded

int basebandCapture_start(const size_t samples)
{
    if ((samples == 0) || (samples > BASEBAND_CAPTURE_MAX))
        return -EINVAL;

    basebandCapture_free();

    capture = malloc(samples * sizeof(int16_t));
    if (capture == NULL)
        return -ENOMEM;

    wantedLen = samples;
    recorded = 0;
    capRate = 0;

    return 0;
}

void basebandCapture_record(const int16_t *samples, const size_t count)
{
    if (recorded >= wantedLen)
        return;

    size_t len = wantedLen - recorded;
    if (count < len)
        len = count;

    if (recorded == 0)
        capRate = inRate;

    memcpy(&capture[recorded], samples, len * sizeof(int16_t));
    recorded += len;
}

void basebandCapture_setRate(const uint32_t rate)
{
    inRate = rate;
}

size_t basebandCapture_read(const size_t offset, int16_t *out,
                            const size_t count)
{
    if (offset >= recorded)
        return 0;

    size_t len = recorded - offset;
    if (count < len)
        len = count;

    memcpy(out, &capture[offset], len * sizeof(int16_t));

    return len;
}

size_t basebandCapture_status(size_t *wanted, uint32_t *rate)
{
    *wanted = wantedLen;
    *rate = capRate;

    return recorded;
}

void basebandCapture_free()
{
    free(capture);
    capture = NULL;
    wantedLen = 0;
    recorded = 0;
    capRate = 0;
}
