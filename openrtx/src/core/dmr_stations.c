/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include "core/dmr_stations.h"
#include "core/stations.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* The talker alias and position fields of the RTX status exist only with
 * CONFIG_DMR. */
#if defined(CONFIG_DMR)

/* DMR addresses are 24 bits wide, as in the link control. */
#define DMR_ID_MASK 0xFFFFFFu

/* Source of the call the previous update saw, 0 for none. */
static uint32_t lastSrc;

/**
 * Write a DMR ID as the callsign of its station.
 *
 * @param id: DMR ID, at most 24 bits.
 * @param call: destination, STATION_CALL_LEN bytes.
 */
static void idToCall(uint32_t id, char *call)
{
    sniprintf(call, STATION_CALL_LEN, "%lu", (unsigned long)(id & DMR_ID_MASK));
}

/**
 * Take the talker alias, complete or its known beginning, as the station's
 * text. An alias longer than the text is cut between two UTF-8 characters.
 * An empty alias leaves the text heard on an earlier call.
 */
static void noteAlias(struct station *s, const rtxStatus_t *status)
{
    const size_t room = sizeof(s->text) - 1;
    const char *alias = status->dmrRxAlias;
    size_t len = strnlen(alias, sizeof(status->dmrRxAlias) - 1);

    if (len == 0)
        return;

    if (len > room) {
        len = room;
        while ((len > 0) && (((uint8_t)alias[len] & 0xC0u) == 0x80u))
            len--;
    }

    memcpy(s->text, alias, len);
    s->text[len] = '\0';
}

/**
 * Take the position of a GPS Info link control. It carries no altitude or
 * velocity, so those of an older position are dropped.
 */
static void notePosition(struct station *s, int32_t latitude, int32_t longitude)
{
    const uint8_t positionFlags = STATION_HAS_POSITION | STATION_HAS_ALTITUDE
                                | STATION_HAS_VELOCITY;

    s->latitude = latitude;
    s->longitude = longitude;
    s->valid = (uint8_t)((s->valid & ~positionFlags) | STATION_HAS_POSITION);
}

void dmrStations_update(const rtxStatus_t *status, uint32_t now)
{
    const bool heard = (status->opMode == OPMODE_DMR)
                    && (status->dmrLcValid != 0) && (status->dmrRxSrcId != 0);
    const uint32_t src = (heard) ? status->dmrRxSrcId : 0;
    char call[STATION_CALL_LEN];

    if (src == 0) {
        lastSrc = 0;
        return;
    }

    idToCall(src, call);

    /* A call marks its station heard once, when it starts. The RTX thread
     * clears the alias and the position of the previous call as the new one
     * starts, and the status is read without a lock: they are taken only
     * from the next update on, once the source has been seen twice. */
    if (src != lastSrc) {
        stations_update(call, STATION_CARRIER_DMR, now);
        lastSrc = src;
        return;
    }

    struct station *s = stations_find(call);
    if (s == NULL)
        return;

    noteAlias(s, status);
    if (status->dmrRxGpsValid != 0)
        notePosition(s, status->dmrRxLatitude, status->dmrRxLongitude);
}

#endif /* CONFIG_DMR */
