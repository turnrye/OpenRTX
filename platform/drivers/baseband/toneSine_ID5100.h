/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ID5100_TONE_SINE_H
#define ID5100_TONE_SINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    TONE_SINE_LEN = 64, ///< Samples in one period
};

/**
 * One period of a sine, peak 508: the stock MAIN's tone table at ROM
 * 0xFFFAD87C, which its CTCSS and DTMF generators both scale by a
 * calibration byte (tone-encode.md in the icom-id5100 analysis).
 */
extern const int16_t toneSine[TONE_SINE_LEN];

#ifdef __cplusplus
}
#endif

#endif // ID5100_TONE_SINE_H
