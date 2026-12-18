/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef APRS_STATION_H
#define APRS_STATION_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The APRS station as the UI thread runs it: the message source registered
 * with the inbox, the stations heard and the traffic log, the beacon from
 * the GPS or the fixed position, and the settings in state.aprs kept where
 * the target keeps them (aprsStation_load(), aprsStation_save()). UI thread
 * only, with the state locked where the UI holds it.
 */

/**
 * Register the APRS message source with the inbox and empty the station
 * table and the traffic log. After messages_init().
 */
void aprsStation_init(void);

/**
 * The mode the inbox runs in: APRS while the selected tuner, or the other
 * one receiving beside it (the data band), is in APRS mode.
 *
 * @param mode: the selected tuner's mode, enum opmode.
 * @return the mode for messages_task().
 */
uint8_t aprsStation_inboxMode(uint8_t mode);

/**
 * Once per UI loop: the beacon's turn, at most once a second, while the
 * selected tuner is in APRS mode; the settings loaded once the target can,
 * and saved a while after they changed.
 *
 * @param nowMs: current time, ms.
 */
void aprsStation_task(long long nowMs);

/**
 * Send a beacon now, whatever the method, as soon as there is a position
 * and the transmitter is free.
 */
void aprsStation_beaconNow(void);

/**
 * Whether a position to beacon is known: the fixed one, or a recent fix.
 *
 * @param lat: set to its latitude, microdegrees, may be NULL.
 * @param lon: set to its longitude, microdegrees, may be NULL.
 * @return true if there is one.
 */
bool aprsStation_position(int32_t *lat, int32_t *lon);

/**
 * A source of callsigns for a destination picker (the UI's suggestions):
 * the stations heard, newest first, each with a label (its symbol's name,
 * or its last comment). Objects and items, which cannot take a message,
 * are left out.
 *
 * @param add: called for each station, in order.
 * @param ctx: add's argument.
 * @return the number of stations offered.
 */
size_t aprsStation_suggest(void (*add)(void *ctx, const char *call,
                                       const char *label),
                           void *ctx);

/**
 * The settings in state.aprs changed: save them a while later.
 */
void aprsStation_settingsChanged(void);

/**
 * Load the stored settings into state.aprs. Provided by the target, or the
 * default that keeps them in RAM.
 *
 * @return zero if stored settings were loaded, -ENOENT if none are stored,
 * -EAGAIN to be asked again later, another negative error code otherwise.
 */
int aprsStation_load(void);

/**
 * Store state.aprs. Provided by the target, or the default that keeps them
 * in RAM.
 *
 * @return zero on success, -EAGAIN to be asked again later, another
 * negative error code otherwise.
 */
int aprsStation_save(void);

#ifdef __cplusplus
}
#endif

#endif /* APRS_STATION_H */
