/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/dmr_codec.h"
#include <string.h>

/*
 * The DMR vocoder of a radio that has none, such as one on the software DMR
 * baseband: never available, so the DMR voice pipeline plays and captures
 * nothing. The DMR operating mode refuses the PTT on these radios
 * (CONFIG_DMR_NO_VOICE).
 */

bool dmr_codec_available(void)
{
    return false;
}

bool dmr_codec_init(void)
{
    return false;
}

void dmr_codec_terminate(void)
{
}

void dmr_codec_encode(uint8_t frame[DMR_CODEC_FRAME_BYTES],
                      const int16_t pcm[DMR_CODEC_PCM_SAMPLES])
{
    (void)pcm;
    memset(frame, 0, DMR_CODEC_FRAME_BYTES);
}

void dmr_codec_decode(int16_t pcm[DMR_CODEC_PCM_SAMPLES],
                      const uint8_t frame[DMR_CODEC_FRAME_BYTES])
{
    (void)frame;
    memset(pcm, 0, DMR_CODEC_PCM_SAMPLES * sizeof(int16_t));
}

#if defined(CONFIG_DMR_DEBUG)
void dmr_codec_selfTest(void)
{
}
#endif
