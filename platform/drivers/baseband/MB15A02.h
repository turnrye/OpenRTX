/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Fujitsu MB15A02 dual-modulus PLL synthesizer (1.1 GHz): the reference
 * (R) and programmable (N) words. Pure arithmetic: the caller clocks the
 * words out, MSB first, and pulses the chip's latch.
 */
#ifndef MB15A02_H
#define MB15A02_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MB15A02_R_BITS 16 ///< [SW][R13..R0][C = 1]
#define MB15A02_N_BITS 19 ///< [B10..B0][A6..A0][C = 0]
#define MB15A02_R_MAX 16383u
#define MB15A02_B_MAX 2047u

/** The 8.33 kHz channel step: its divisions are by 8333.3 Hz. */
#define MB15A02_STEP_8K33 8330u

/**
 * Divide a frequency by a step, rounded to the nearest, as the ID-5100's
 * stock SUB firmware does: (x / (step / 2) + 1) / 2; the 8.33 kHz step
 * divides 3x by 25000.
 *
 * @param x: frequency, or reference, in Hz.
 * @param step: comparison step in Hz, nonzero.
 * @return the divisor.
 */
uint32_t mb15a02_div(uint32_t x, uint32_t step);

/**
 * The R word.
 *
 * @param r: reference divisor, at most MB15A02_R_MAX.
 * @param sw: prescaler 64/65 (true) or 128/129 (false).
 * @return the 16-bit word.
 */
uint32_t mb15a02_rWord(uint32_t r, bool sw);

/**
 * The N word: N = P * B + A with P 64 (sw) or 128.
 *
 * @param n: total divisor.
 * @param sw: prescaler 64/65 (true) or 128/129 (false).
 * @return the 19-bit word.
 */
uint32_t mb15a02_nWord(uint32_t n, bool sw);

/**
 * Whether the chip can divide by these: R in 14 bits, B in 11 bits and at
 * least A (the dual-modulus condition).
 *
 * @return true if both words are valid.
 */
bool mb15a02_valid(uint32_t r, uint32_t n, bool sw);

#ifdef __cplusplus
}
#endif

#endif /* MB15A02_H */
