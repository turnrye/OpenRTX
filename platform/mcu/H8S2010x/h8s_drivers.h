/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * H8S/20103 group drivers: watchdog, millisecond tick on Timer RC, the D/A,
 * and SCI3_2 as a clocked synchronous slave moving a duplex block by DTC.
 */
#ifndef H8S_DRIVERS_H
#define H8S_DRIVERS_H

#include <stdbool.h>
#include <stdint.h>

/**
 * Start the watchdog: a reset after about 107 ms without a kick
 * (phi/8192, 256 counts at 19.6608 MHz).
 */
void wdt_start(void);

/** Restart the watchdog's count. */
void wdt_kick(void);

/** Stop the watchdog (before handing over to code that does not kick it). */
void wdt_stop(void);

/** Start the 1 ms tick: Timer RC compare match A, phi/4. */
void tick_init(void);

/** @return milliseconds since tick_init(), wrapping. */
uint32_t tick_ms(void);

/** Busy wait, interrupts may be off: Timer RC's free-running count. */
void tick_delayUs(uint16_t us);

/** Power the D/A on with both outputs enabled at 0. */
void dac_init(void);

/** Set a D/A output, channel 0 or 1. */
void dac_set(uint8_t ch, uint8_t value);

/** SCI3_2: clocked synchronous, external clock, pins as GPIO. */
void sci2_init(void);

/**
 * Arm a duplex block: the DTC sends tx[0..n) on TXD_2 and stores RXD_2 into
 * rx[0..n) as the master clocks, P26/P27 taken by the SCI. For a burst
 * whose start the master just signalled.
 */
void sci2_arm(const uint8_t *tx, uint8_t *rx, uint16_t n);

/**
 * Stop a block: transmitter and receiver off, P26/P27 back to GPIO.
 *
 * @param error: set if the receiver overran.
 * @return bytes received.
 */
uint16_t sci2_stop(bool *error);

/** The receiver's DTC finished or overran: SCI3_2 RXI/ERI, from the ISR. */
void sci2_rxIrq(void);

/** The transmitter's DTC finished: SCI3_2 TXI, from the ISR. */
void sci2_txIrq(void);

/** Called from the 1 ms tick's interrupt, may be defined by the target. */
void tick_hook(void);

#endif /* H8S_DRIVERS_H */
