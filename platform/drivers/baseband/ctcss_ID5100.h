/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ID5100_CTCSS_H
#define ID5100_CTCSS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * CTCSS on the ID-5100, both directions.
 *
 * Transmit: the main's D/A channel 0 (DA0 = P66) feeds the DTCS net's
 * RC ladder, which sums into the SC-1445's OP2 -- the modulator's voice
 * summing node, the same point stock's CTCSS rides. A 16-entry sine
 * table stepped by the TPU0's compare match (16 samples per tone
 * period) makes the tone while the transmitter is keyed.
 *
 * Receive: the discriminator's tone-filter output (L_DTCSIN) reads on
 * AN12; the TPU1 samples it at 2 kHz, and the shared Goertzel detector
 * (50 tones, coefficients computed for that rate) watches the stream.
 */

/** Start sending the tone, or stop it (deciHz 0). Call around the key. */
void ctcss_txStart(uint16_t deciHz);

/** Stop the tone and the D/A. */
void ctcss_txStop();

/** Start or stop the receive sampler (the squelch's tone gate). */
void ctcss_rxStart();
void ctcss_rxStop();

/**
 * Feed the detector the samples taken since the last call and say
 * whether the given tone is on the air.
 *
 * @param deciHz: the tone in deci-Hz (the ctcss_tone table's units).
 * @return true when that tone is detected.
 */
bool ctcss_rxTone(uint16_t deciHz);

/**
 * Set the transmitted tone's peak deviation, from the next ctcss_txStart().
 *
 * @param hz: peak deviation in Hz.
 */
void ctcss_setDeviation(uint16_t hz);

/**
 * A CTCSS tone by its number in the 50-tone list, 0 = 67.0 Hz to 49 =
 * 254.1 Hz, the numbering CAT's CN command uses.
 *
 * @param idx: tone number.
 * @return the tone in deci-Hz, 0 for a number out of the list.
 */
uint16_t ctcss_toneAt(uint8_t idx);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_CTCSS_H */
