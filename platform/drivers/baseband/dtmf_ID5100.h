/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ID5100_DTMF_H
#define ID5100_DTMF_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * DTMF on the ID-5100's transmitter.
 *
 * The main's D/A channel 1 (DA1 = P67) drives the DTMF/beep net, which
 * sums into the modulator (rx610-radio-control.md, dual-cpu-architecture.md);
 * DTMUTE (PG3, low = mute) opens it while a tone is sent. The TPU2 runs an
 * 8 kHz sampler that sums the key's two tones into the D/A.
 */

/**
 * Send a key's tone pair until dtmf_stop(). A tone already sending changes
 * to the new key.
 *
 * @param row: the low tone, 0-3 (697, 770, 852, 941 Hz).
 * @param col: the high tone, 0-3 (1209, 1336, 1477, 1633 Hz).
 */
void dtmf_start(uint8_t row, uint8_t col);

/**
 * Stop the tone and mute the DTMF net.
 */
void dtmf_stop();

/**
 * Set the amplitude of each of the two tones, for the bench.
 *
 * @param counts: peak of one tone in D/A counts (10 bits, centred on 512).
 */
void dtmf_setLevel(uint16_t counts);

/**
 * @return how many samples the tone sampler has made (diagnostics).
 */
uint32_t dtmf_samples();

#ifdef __cplusplus
}
#endif

#endif // ID5100_DTMF_H
