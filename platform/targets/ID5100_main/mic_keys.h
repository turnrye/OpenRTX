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

/* The decoded keys, in bench-labeled matrix-code order. */
enum {
    MIC_UP = 0,
    MIC_DOWN,
    MIC_VFOMR,
    MIC_HOMECALL,
    MIC_MAINDUAL,
    MIC_F1,
    MIC_F2,
    MIC_CLR,
    MIC_ENT,
    MIC_KEY_N
};

/** @return true once, when key idx (0..MIC_KEY_N-1) was just pressed. */
bool micKeys_pressed(unsigned idx);

/**
 * Drive the nine keys by hand (the console's micforce: the bench and the
 * QEMU harness). Bits 0 in either byte releases the override.
 *
 * @param bits: bit n = key n held.
 */
void micKeys_force(uint16_t bits);

/** @return true once, when key idx (0..MIC_KEY_N-1) was just released. */
bool micKeys_released(unsigned idx);

/** @return true while key idx (0..MIC_KEY_N-1) is held. */
bool micKeys_held(unsigned idx);

/**
 * @return a 15-byte status packet: [0..1] the held-key bits (bit n = key
 * n), [2] bit0 enabled / bit1 a frame is waiting, [3..4] the ISR entry
 * count, [5] the live P27 level, [6] the last cell width's low byte,
 * [7..8] the poll heartbeat, [9..12] the last frame's tick, [13..14] the
 * last frame's payload bytes.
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
