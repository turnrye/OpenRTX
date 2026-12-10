/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_STATIONS_H
#define DSTAR_STATIONS_H

#include "rtx/rtx.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Translate what the D-STAR receiver hears into the station list: the MY
 * callsign of each transmission, and its slow data text message as the
 * station's text. Called once per UI loop with the status copy the RTX
 * thread hands over.
 *
 * @param status: current RTX status.
 * @param now: current time, in seconds.
 */
void dstarStations_update(const rtxStatus_t *status, uint32_t now);

#ifdef __cplusplus
}
#endif

#endif /* DSTAR_STATIONS_H */
