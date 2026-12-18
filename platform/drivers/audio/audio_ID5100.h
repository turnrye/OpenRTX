/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef AUDIO_ID5100_H
#define AUDIO_ID5100_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The DSP audio streams' counters, for the console. */
struct audioId5100Diag {
    uint16_t spkStarts;  /* speaker streams started (a codec decoding) */
    uint16_t spkRejects; /* refused: not 8 kHz double-buffered */
    uint16_t spkSyncs;   /* speaker halves written */
    uint16_t micStarts;  /* mic streams started (a codec encoding) */
    uint16_t micFails;   /* refused or ended: no DSP mic, a read timed out */
};

/**
 * @param out: filled with the counters.
 */
void audioId5100_diag(struct audioId5100Diag *out);

#ifdef __cplusplus
}
#endif

#endif /* AUDIO_ID5100_H */
