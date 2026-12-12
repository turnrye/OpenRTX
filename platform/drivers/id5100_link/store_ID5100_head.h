/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef STORE_ID5100_HEAD_H
#define STORE_ID5100_HEAD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Head side of the settings and codeplug, which the main unit keeps in its
 * EEPROM. Implements nvmem.h and cps_io.h over the link:
 *
 * - settings and the VFO are fetched once at boot (2 s at most, defaults if
 *   the main unit does not answer), kept in RAM, and written back by the rtx
 *   task 2 s after they last changed;
 * - codeplug records are fetched on demand through a small cache, emptied
 *   when the main unit reports a new codeplug generation.
 */

/** Storage state before the main unit has reported one. */
#define ID5100_STORE_UNKNOWN 0xFF

/**
 * Handle a frame from the main unit; called by the rtx proxy for every
 * frame, under its receive lock.
 *
 * @param type: message type.
 * @param body: message body.
 * @param len: body length.
 */
void id5100Store_onFrame(uint8_t type, const uint8_t *body, size_t len);

/**
 * Write the settings back once they have settled; called by the rtx task
 * under the proxy's receive lock.
 *
 * @param now: current tick, in ms.
 */
void id5100Store_task(long long now);

/**
 * @return the main unit's storage state (enum link_store_state), or
 * ID5100_STORE_UNKNOWN. LINK_STORE_NOT_INIT means settings are not kept
 * across power cycles until the EEPROM is initialised (main console eeinit).
 */
uint8_t id5100Store_state();

#ifdef __cplusplus
}
#endif

#endif /* STORE_ID5100_HEAD_H */
