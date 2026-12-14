/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ID5100_MIC_KEYS_H
#define ID5100_MIC_KEYS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The HM-207 keypad's serial decoder: call from a periodic loop (it gates on
 * the mic's presence and consumes decoded frames). The ISR is attached on
 * enable.
 */
void micKeys_poll();

/** @return true once, when key idx (0-7) was just pressed. */
bool micKeys_pressed(unsigned idx);

/** @return true once, when key idx (0-7) was just released. */
bool micKeys_released(unsigned idx);

/** @return true while key idx (0-7) is held. */
bool micKeys_held(unsigned idx);

/**
 * @return six status bytes: [0] = the key bits (bit n = key n held), [1] =
 * bit0 = enabled, bit1 = a frame is waiting, [2..3] = the ISR entry count,
 * [4] = the last edge's level, [5] = the last edge's width (low byte).
 */
const uint8_t *micKeys_state();

/**
 * The recent edge widths from the ISR, oldest first.
 *
 * @param widths: the pulse widths in capture-timer counts.
 * @param levels: the level after each edge.
 * @param max: the arrays' size.
 * @return how many entries were filled.
 */
unsigned micKeys_capture(uint16_t widths[], bool levels[], unsigned max);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_MIC_KEYS_H */
