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
 * @return two status bytes: [0] = the key bits (bit n = key n held), [1] =
 * bit0 = enabled, bit1 = a frame is waiting.
 */
const uint8_t *micKeys_state();

#ifdef __cplusplus
}
#endif

#endif /* ID5100_MIC_KEYS_H */
