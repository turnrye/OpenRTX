/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TUNER_STORE_H
#define TUNER_STORE_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The second tuner of the ID-5100, kept in the radio's settings area beside
 * its VFO: which tuner is selected, whether both receive, and the other
 * tuner's mode, channel and VFO. The selected tuner's VFO is vfo.c's.
 *
 * Load it over the state's defaults, after state_init().
 */
void tunerStore_load();

/**
 * Save it once it has not changed for a few seconds, and at power-off.
 *
 * @param now: the tick, ms; 0 to save at once if it changed.
 */
void tunerStore_task(long long now);

#ifdef __cplusplus
}
#endif

#endif // TUNER_STORE_H
