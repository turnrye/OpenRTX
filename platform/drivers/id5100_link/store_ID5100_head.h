/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef STORE_ID5100_HEAD_H
#define STORE_ID5100_HEAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Head side of the settings and codeplug, which the main unit keeps in its
 * EEPROM. Implements nvmem.h and cps_io.h over the link:
 *
 * - settings and the VFO go through master's settings.c and vfo.c, on an NVM
 *   device that is the head's 512-byte area in the main unit's EEPROM. It is
 *   fetched once at boot (2 s at most; without the main unit the reads fail
 *   and defaults are used) into a RAM mirror; writes land in the mirror and
 *   the rtx task sends the changed blocks back. After a boot without the
 *   main unit, nothing is written back if the main unit turns out to hold an
 *   area of its own;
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
 * Send the changed part of the NVM area back to the main unit; called by
 * the rtx task under the proxy's receive lock.
 *
 * @param now: current tick, in ms.
 */
void id5100Store_task(long long now);

/**
 * Write the changed part of the NVM area back and wait for the main unit to
 * take it; for the shutdown, after state_terminate() and with the rtx task
 * stopped.
 *
 * @param timeout: longest wait, in ms.
 * @return true if nothing is left to write.
 */
bool id5100Store_flush(unsigned timeout);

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
