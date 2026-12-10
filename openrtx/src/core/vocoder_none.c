/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/vocoder.h"
#include <errno.h>

/* A D-STAR frame: 72 bits of AMBE, 20 ms of speech. */
enum dstarFrame {
    DSTAR_FRAME_BYTES = 9,
    DSTAR_PCM_SAMPLES = 160,
};

static int noneInit(void)
{
    return -ENOTSUP;
}

static void noneTerminate(void)
{
}

static int noneEncode(const int16_t *pcm, uint8_t *frame)
{
    (void)pcm;
    (void)frame;
    return -ENOTSUP;
}

static int noneDecode(const uint8_t *frame, int16_t *pcm)
{
    (void)frame;
    (void)pcm;
    return -ENOTSUP;
}

const struct vocoder_ops dstar_vocoder_none = {
    .name = "none",
    .init = noneInit,
    .terminate = noneTerminate,
    .encode = noneEncode,
    .decode = noneDecode,
    .frameBytes = DSTAR_FRAME_BYTES,
    .pcmSamples = DSTAR_PCM_SAMPLES,
};
