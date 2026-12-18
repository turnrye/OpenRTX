/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MB15A02 words, see MB15A02.h. The arithmetic follows the ID-5100's stock
 * SUB firmware (sub-cpu-study.md 2.5).
 */
#include "MB15A02.h"

uint32_t mb15a02_div(uint32_t x, uint32_t step)
{
    uint32_t d;

    if (step == MB15A02_STEP_8K33) {
        x *= 3u;
        d = 12500u;
    } else {
        d = step >> 1;
    }

    if (d == 0)
        return 0;

    return ((x / d) + 1u) >> 1;
}

uint32_t mb15a02_rWord(uint32_t r, bool sw)
{
    return (sw ? 0x8000UL : 0) | ((r & 0x3FFFUL) << 1) | 1u;
}

uint32_t mb15a02_nWord(uint32_t n, bool sw)
{
    uint32_t b, a;

    if (sw) {
        b = n >> 6;
        a = n & 0x3Fu;
    } else {
        b = n >> 7;
        a = n & 0x7Fu;
    }

    return ((b & 0x7FFUL) << 8) | (a << 1);
}

bool mb15a02_valid(uint32_t r, uint32_t n, bool sw)
{
    const uint32_t b = sw ? (n >> 6) : (n >> 7);
    const uint32_t a = sw ? (n & 0x3Fu) : (n & 0x7Fu);

    return (r >= 2) && (r <= MB15A02_R_MAX) && (b <= MB15A02_B_MAX) && (b >= a);
}
