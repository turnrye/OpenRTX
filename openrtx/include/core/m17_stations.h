/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef M17_STATIONS_H
#define M17_STATIONS_H

#include "rtx/rtx.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Translate what the M17 receiver hears into the station list: the source
 * of each transmission, with or without position, its GNSS position when
 * the transmission carries one, and its meta text as the station's text.
 * Called once per UI loop with the status copy the RTX thread hands over.
 *
 * @param status: current RTX status.
 * @param now: current time, in seconds.
 */
void m17Stations_update(const rtxStatus_t *status, uint32_t now);

#ifdef __cplusplus
}
#endif

#endif /* M17_STATIONS_H */
