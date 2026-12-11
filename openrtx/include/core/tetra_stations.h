/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_STATIONS_H
#define TETRA_STATIONS_H

#include "rtx/rtx.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Translate what the TETRA receiver hears into the station list. A station
 * is keyed by its short subscriber identity, written in decimal. The talker
 * of a call is noted when it starts to talk, and a position report of the
 * location information protocol marks its sender heard with that position.
 * Called once per UI loop with the status the RTX thread publishes.
 *
 * @param status: current RTX status.
 * @param now: current time, in seconds.
 */
void tetraStations_update(const rtxStatus_t *status, uint32_t now);

#ifdef __cplusplus
}
#endif

#endif /* TETRA_STATIONS_H */
