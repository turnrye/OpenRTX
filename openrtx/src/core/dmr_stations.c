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

/* A position reported in packet data, as the status shows it. */
struct dataReport {
    int32_t latitude;
    int32_t longitude;
    uint32_t srcId;
};

/* Source of the call the previous update saw, 0 for none. */
static uint32_t lastSrc;

/* The report the previous update saw, and the last one taken. */
static struct dataReport seenReport;
static struct dataReport takenReport;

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
 * Take the position of a GPS Info link control or a packet data report. Only
 * the coordinates reach the status, so the altitude and velocity of an older
 * position are dropped.
 */
static void notePosition(struct station *s, int32_t latitude, int32_t longitude)
{
    const uint8_t positionFlags = STATION_HAS_POSITION | STATION_HAS_ALTITUDE
                                | STATION_HAS_VELOCITY;

    s->latitude = latitude;
    s->longitude = longitude;
    s->valid = (uint8_t)((s->valid & ~positionFlags) | STATION_HAS_POSITION);
}

static bool sameReport(const struct dataReport *a, const struct dataReport *b)
{
    return (a->srcId == b->srcId) && (a->latitude == b->latitude)
        && (a->longitude == b->longitude);
}

/**
 * Take a position reported in packet data, LRRP or LIP, as its station's
 * position, and mark the station heard. The status carries no sequence
 * number, so a report is told apart from the last one by its content, and
 * a report sent again unchanged is not taken again. The status is read
 * without a lock: a report is taken once two updates read it the same.
 */
static void noteDataPosition(const rtxStatus_t *status, uint32_t now)
{
    const struct dataReport report = {
        .latitude = status->dmrDataLatitude,
        .longitude = status->dmrDataLongitude,
        .srcId = status->dmrDataSrcId & DMR_ID_MASK,
    };
    const bool stable = sameReport(&report, &seenReport);

    seenReport = report;
    if ((status->dmrDataPosValid == 0) || (report.srcId == 0) || (!stable)
        || (sameReport(&report, &takenReport)))
        return;

    takenReport = report;

    char call[STATION_CALL_LEN];
    idToCall(report.srcId, call);

    struct station *s = stations_update(call, STATION_CARRIER_DMR, now);
    if (s != NULL)
        notePosition(s, report.latitude, report.longitude);
}

void dmrStations_update(const rtxStatus_t *status, uint32_t now)
{
    noteDataPosition(status, now);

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
