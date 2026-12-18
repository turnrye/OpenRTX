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
 * writes there (Radio::dvRegs()). At most RADIO_ID5100_LEVEL_MAX_M17.
 *
 * @param hz: TX frequency.
 * @return the level, 16384 without a DV calibration in the cal block.
 */
uint16_t radioId5100_m17Level(uint32_t hz);

/**
 * The highest DSP TX level of each mode's outer symbol: its shaper
 * overshoots the outer symbol (peak / outer: M17 1.46, DMR 1.89, P25 C4FM
 * 2.49, D-STAR 1.00) and the DAC clips at 32767; about 7 % margin below
 * that (id5100-dsp docs/protocol.md, d5d0fc1, "DAC headroom").
 */
#define RADIO_ID5100_LEVEL_MAX_M17 21000u
#define RADIO_ID5100_LEVEL_MAX_DMR 16000u
#define RADIO_ID5100_LEVEL_MAX_P25 12300u
#define RADIO_ID5100_LEVEL_MAX_DSTAR 30500u
/** AFSK: the stronger tone's peak is the level; about 0.9 dB below 32767 */
#define RADIO_ID5100_LEVEL_MAX_AFSK 29500u

/** APRS AFSK: peak deviation of the stronger tone (space, pre-emphasised) */
#define RADIO_ID5100_AFSK_DEV_HZ 3000u

/**
 * The DSP's TX level that gives an outer deviation at a frequency, as
 * radioId5100_m17Level() M17's, with the reg 6 the next DV key-up writes.
 * Above maxLevel the level stays there and the deviation falls short:
 * radioId5100_dvDeviation() tells by how much.
 *
 * @param hz: TX frequency.
 * @param outerHz: the outer deviation wanted, Hz.
 * @param maxLevel: the mode's highest level (RADIO_ID5100_LEVEL_MAX_*).
 * @return the level, 2048 to maxLevel.
 */
uint16_t radioId5100_dvLevel(uint32_t hz, uint32_t outerHz, uint16_t maxLevel);

/**
 * The outer deviation a DSP TX level gives at a frequency, from the same DV
 * deviation calibration and reg 6 as radioId5100_dvLevel().
 *
 * @param hz: TX frequency.
 * @param level: the DSP's TX level.
 * @return the deviation, Hz; 0 without a reg 6.
 */
uint32_t radioId5100_dvDeviation(uint32_t hz, uint16_t level);

/** The last digital key-up's level (M17, DMR, P25, D-STAR), for the bench. */
struct radioId5100DvKeyUp {
    uint32_t hz;     ///< TX frequency, 0 before the first
    uint16_t wantHz; ///< The mode's outer deviation
    uint16_t level;  ///< The DSP's level set
    uint16_t devHz;  ///< The outer deviation it gives (short if clamped)
    uint8_t opMode;  ///< OPMODE_*
};

/**
 * Get the last digital key-up's level and deviation.
 *
 * @param out: filled in.
 */
void radioId5100_lastDvKeyUp(struct radioId5100DvKeyUp *out);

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
