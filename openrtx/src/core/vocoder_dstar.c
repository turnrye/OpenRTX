/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/vocoder.h"
#include <mbefx/ambe.h>
#include <errno.h>
#include <stdlib.h>

/*
 * The D-STAR vocoder: the AMBE 3600x2400 decoder of mbelib-fx. It decodes
 * and does not encode. The decoder corrects the frame's FEC itself, plays
 * a frame it cannot use as the one before, and mutes after three of them.
 */

static struct ambe_decoder *decoder;

static int ambeInit(void)
{
    // Allocated while D-STAR is the mode, not for the whole run
    decoder = malloc(sizeof(struct ambe_decoder));
    if (decoder == NULL)
        return -ENOMEM;

    ambe_decoderInit(decoder);
    return 0;
}

static void ambeTerminate(void)
{
    free(decoder);
    decoder = NULL;
}

static void ambeReset(void)
{
    ambe_decoderInit(decoder);
}

static int ambeDecode(const uint8_t *frame, int16_t *pcm)
{
    ambe_decode(decoder, frame, pcm);
    return 0;
}

const struct vocoder_ops dstar_vocoder_ambe = {
    .name = "AMBE",
    .init = ambeInit,
    .terminate = ambeTerminate,
    .encode = NULL,
    .decode = ambeDecode,
    .frameBytes = AMBE_FRAME_BYTES,
    .pcmSamples = MBEFX_FRAME_SAMPLES,
    .reset = ambeReset,
};
