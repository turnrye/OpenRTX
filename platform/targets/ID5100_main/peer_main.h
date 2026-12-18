/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_MAIN_H
#define PEER_MAIN_H

#include <pthread.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Start core/peer on the main unit, in the radio role: the head on SCI1.
 * The state must be loaded.
 *
 * @param rtxMutex: the mutex guarding the rtx configuration.
 * @return zero on success, a negative errno code otherwise.
 */
int peerMain_init(pthread_mutex_t *rtxMutex);

/**
 * Configure the rtx from the state: at boot, before any UI is linked, and
 * whenever the state changes what the rtx runs with.
 */
void peerMain_configure();

/**
 * @return how many times the rtx was reconfigured since boot (each copies a
 * new status in: an M17 call's LSF fields with it, not its counters).
 */
uint16_t peerMain_configures();

/**
 * @return true while the other tuner is held muted: it is on the frequency
 * the selected tuner receives in a digital mode, whose carrier it would
 * play as FM noise.
 */
bool peerMain_monitorHeld();

/**
 * Get a band's [SQL] knob as the head last sent it (diagnostics).
 *
 * @param band: 0 band A, 1 band B.
 * @return the knob, 0-255, or -1 before the first.
 */
int peerMain_sqlKnob(uint8_t band);

/**
 * Get how often the selected tuner changed since boot, the store's restore
 * not counted, and when it last did.
 *
 * @param count: the number of changes.
 * @param at: the tick of the last one, ms.
 */
void peerMain_selectChanges(uint32_t *count, long long *at);

/** Where a change of the selected tuner came from. */
enum selectOrigin {
    SEL_LINK = 0,  ///< A proposal over the link
    SEL_MIC = 1,   ///< One within 2 s of the mic's F2 (or micforce)
    SEL_LOCAL = 2, ///< A local configure: the console, CAT
    SEL_ORIGINS = 3,
};

/**
 * Get the changes of the selected tuner by origin, counted across resets
 * since power-on.
 *
 * @param count: the counts, by selectOrigin.
 */
void peerMain_selectOrigins(uint32_t count[SEL_ORIGINS]);

#ifdef __cplusplus
}
#endif

#endif /* PEER_MAIN_H */
