/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * DMR's voice codec (interfaces/dmr_codec.h) on the vocoder interface: the
 * AMBE+2 provider the target names for VOCODER_AMBE2 (core/vocoder.h),
 * wherever it runs. For the radios whose DMR baseband does not bring a
 * codec of its own; without a provider DMR runs without voice.
 */

#include "interfaces/dmr_codec.h"
#include "core/vocoder.h"
#include <string.h>

static const struct vocoder_ops *codec;
static bool running;

/**
 * The provider, if its frames are DMR's.
 */
static const struct vocoder_ops *provider(void)
{
    const struct vocoder_ops *ops = vocoder_provider(VOCODER_AMBE2);
    if ((ops == NULL) || (ops->frameBytes != DMR_CODEC_FRAME_BYTES)
        || (ops->pcmSamples != DMR_CODEC_PCM_SAMPLES))
        return NULL;

    return ops;
}

bool dmr_codec_available(void)
{
    return provider() != NULL;
}

bool dmr_codec_init(void)
{
    if (running)
        return true;

    codec = provider();
    if ((codec == NULL) || (codec->init() != 0))
        return false;

    running = true;
    return true;
}

void dmr_codec_terminate(void)
{
    if (running)
        codec->terminate();

    running = false;
}

void dmr_codec_encode(uint8_t frame[DMR_CODEC_FRAME_BYTES],
                      const int16_t pcm[DMR_CODEC_PCM_SAMPLES])
{
    if (!running || (codec->encode == NULL) || (codec->encode(pcm, frame) < 0))
        memset(frame, 0, DMR_CODEC_FRAME_BYTES);
}

void dmr_codec_decode(int16_t pcm[DMR_CODEC_PCM_SAMPLES],
                      const uint8_t frame[DMR_CODEC_FRAME_BYTES])
{
    if (!running || (codec->decode(frame, pcm) < 0))
        memset(pcm, 0, DMR_CODEC_PCM_SAMPLES * sizeof(int16_t));
}

#if defined(CONFIG_DMR_DEBUG)
void dmr_codec_selfTest(void)
{
}
#endif
