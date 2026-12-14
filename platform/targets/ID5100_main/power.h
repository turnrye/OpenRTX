/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef POWER_H
#define POWER_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Power key (PWRSW, P30/IRQ0), supply alarm (PDV, P11/IRQ1) and supply hold
 * (PCON, P55) of the main unit, handled as the stock firmware does. The CPU
 * is always powered: "off" is PCON low with the CPU in software standby, and
 * a wake resets it into a normal boot.
 *
 * Decide at boot whether the radio comes on: never while the supply is
 * failing; after a power-off by the key only with the key held for 300 ms;
 * otherwise (DC connect) as it was left. Returns with PCON high, or stays
 * off. A supply failure while on resets the CPU.
 */
void power_init();

/**
 * Debounce the power key; call every few milliseconds while on.
 *
 * @return true while the key, released once since power-on, has been held
 * for 400 ms.
 */
bool power_keyOff();

/**
 * Power off by the key: remember it for the next DC connect, drop PCON and
 * wait in software standby for the key. Does not return.
 */
void power_off();

/**
 * Reset the CPU with the supply kept on: the radio comes straight back on.
 * Interrupts are masked and every interrupt enable cleared first, as before
 * the reset in standby. Does not return.
 */
void power_reset() __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#endif // POWER_H
