/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_MAIN_H
#define PEER_MAIN_H

#include <pthread.h>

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
 * @return the band A [SQL] knob as the head last sent it, 0-255, or -1
 * before the first (diagnostics).
 */
int peerMain_sqlKnob();

#ifdef __cplusplus
}
#endif

#endif /* PEER_MAIN_H */
