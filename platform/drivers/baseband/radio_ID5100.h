/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RADIO_ID5100_H
#define RADIO_ID5100_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Give the rtx the receiver of the selected tuner: it squelches on RSSI and
 * gates the audio of that receiver from now on. The other receiver is the
 * caller's to set up.
 *
 * @param band: 0 for receiver A, 1 for B.
 */
void radioId5100_select(uint8_t band);

/** M17's outer deviation, Hz. */
#define RADIO_ID5100_M17_OUTER_HZ 2400u

/**
 * The DSP's M17 TX level that gives M17's outer deviation at a frequency:
 * from the DV deviation calibration in the EEPROM (store_dvCalRead(): the
 * outer deviation at level 16384 and reg 6 = 255, per band), or the bench's
 * UHF value of 2026-12-18 (1971 Hz) without one, and the reg 6 a key-up
 * writes there (Radio::dvRegs()). At most 21000, where M17's symbol peaks
 * (1.46 times the level) stay under the DAC's 32767.
 *
 * @param hz: TX frequency.
 * @return the level, 16384 without a DV calibration in the cal block.
 */
uint16_t radioId5100_m17Level(uint32_t hz);

/**
 * The DSP's TX level that gives an outer deviation at a frequency, as
 * radioId5100_m17Level() M17's, with the reg 6 the next DV key-up writes.
 *
 * @param hz: TX frequency.
 * @param outerHz: the outer deviation wanted, Hz.
 * @return the level, 2048 to 21000.
 */
uint16_t radioId5100_dvLevel(uint32_t hz, uint32_t outerHz);

/**
 * Store a measured outer deviation for the band of the last DV key-up,
 * scaled to level 16384 and reg 6 = 255 with the level and reg 6 it used.
 *
 * @param measuredHz: the outer deviation measured.
 * @param level: the DSP's TX level then.
 * @param stored: set to the value stored.
 * @return 0, -EINVAL without a DV key-up, or the store's error.
 */
int radioId5100_m17DevCal(uint16_t measuredHz, uint16_t level,
                          uint16_t *stored);

#ifdef __cplusplus
}
#endif

#endif // RADIO_ID5100_H
