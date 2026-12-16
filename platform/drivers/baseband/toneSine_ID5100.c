/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "toneSine_ID5100.h"

/* Read from the stock MAIN image (MAIN_0x00f00000.bin, offset 0xAD87C,
 * 64 big-endian int16) */
const int16_t toneSine[TONE_SINE_LEN] = {
    0,    48,   96,   148,  192,  240,  280,  320,  360,  392,  424,
    448,  468,  488,  500,  504,  508,  504,  500,  488,  468,  448,
    424,  392,  360,  320,  280,  240,  192,  148,  96,   48,   0,
    -52,  -100, -152, -196, -244, -284, -324, -364, -396, -428, -452,
    -472, -492, -504, -508, -512, -508, -504, -492, -472, -452, -428,
    -396, -364, -324, -284, -244, -196, -152, -100, -52,
};
