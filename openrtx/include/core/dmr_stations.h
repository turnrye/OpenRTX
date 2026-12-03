/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_STATIONS_H
#define DMR_STATIONS_H

#include "rtx/rtx.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Translate what the DMR receiver hears into the station list. A station is
 * keyed by its DMR ID, written in decimal. The source of each call is noted
 * once, when the call starts; its talker alias becomes the station's text,
 * and the position of its GPS Info link control becomes the station's
 * position. A position reported in packet data, LRRP or LIP, marks its
 * station heard with that position. Called once per UI loop with the status
 * the RTX thread publishes.
 *
 * @param status: current RTX status.
 * @param now: current time, in seconds.
 */
void dmrStations_update(const rtxStatus_t *status, uint32_t now);

#ifdef __cplusplus
}
#endif

#endif /* DMR_STATIONS_H */
