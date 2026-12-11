/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include "core/stations.h"
#include "core/tetra_stations.h"

#include <stdbool.h>
#include <stdio.h>

/* The TETRA fields of the RTX status exist only with CONFIG_TETRA. */
#if defined(CONFIG_TETRA)

/* Talker of the call the previous update saw, 0 for none. */
static uint32_t lastSrc;

/* Sequence number of the last position taken. */
static uint8_t lastPosSeq;

/**
 * Mark the station of an identity heard.
 *
 * @param ssi: short subscriber identity.
 * @param now: current time, in seconds.
 * @return its station, or NULL if the list has no room.
 */
static struct station *heard(uint32_t ssi, uint32_t now)
{
    char call[STATION_CALL_LEN];

    snprintf(call, sizeof(call), "%lu", (unsigned long)ssi);
    return stations_update(call, STATION_CARRIER_TETRA, now);
}

void tetraStations_update(const rtxStatus_t *status, uint32_t now)
{
    const bool talking = (status->opMode == OPMODE_TETRA)
                      && (status->tetraRxCall != 0)
                      && (status->tetraRxSrcId != 0);
    const uint32_t src = (talking) ? status->tetraRxSrcId : 0;

    /* Each talker is noted once, when it starts to talk */
    if ((src != 0) && (src != lastSrc))
        heard(src, now);
    lastSrc = src;

    /* A position report, of the location information protocol */
    const uint8_t seq = status->tetraRxPosSeq;
    if ((status->opMode != OPMODE_TETRA) || (seq == lastPosSeq))
        return;

    lastPosSeq = seq;
    if ((seq == 0) || (status->tetraRxPosSrcId == 0))
        return;

    struct station *s = heard(status->tetraRxPosSrcId, now);
    if (s == NULL)
        return;

    const uint8_t positionFlags = STATION_HAS_POSITION | STATION_HAS_ALTITUDE
                                | STATION_HAS_VELOCITY;

    s->latitude = status->tetraRxLatitude;
    s->longitude = status->tetraRxLongitude;
    s->valid = (uint8_t)((s->valid & ~positionFlags) | STATION_HAS_POSITION);
}

#endif /* CONFIG_TETRA */
