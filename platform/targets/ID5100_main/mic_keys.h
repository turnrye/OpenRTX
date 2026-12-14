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

/** Decode one pin sample: call every tick (1 kHz) from a poll loop. */
void micKeys_poll();

/** Age the key states; call every tick after micKeys_poll(). */
void micKeys_tick();

/** @return true once, when key idx (0-7) was just pressed. */
bool micKeys_pressed(unsigned idx);

/** @return true once, when key idx (0-7) was just released. */
bool micKeys_released(unsigned idx);

/** @return true while key idx (0-7) is held. */
bool micKeys_held(unsigned idx);

/** @return the 4-byte key-state bit map (stock 0x1129D..A0 layout). */
const uint8_t *micKeys_bits();

#ifdef __cplusplus
}
#endif

#endif /* ID5100_MIC_KEYS_H */
