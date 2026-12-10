/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/m17_stations.h"
#include "core/stations.h"

#include <stdbool.h>
#include <string.h>

/* Bits of the valid field of the M17 GNSS metadata in rtxStatus */
enum m17GnssValid {
    M17_GNSS_POSITION = 1,
    M17_GNSS_ALTITUDE = 2,
    M17_GNSS_VELOCITY = 4,
};

/* Whether the previous call heard a transmission, and the GNSS metadata
 * sequence it last stored. */
static bool wasHeard;
static uint8_t lastSeq;

/**
 * Store the GNSS position an M17 transmission carried. The flags the
 * sender did not set are cleared; those from other carriers are kept.
 */
static void notePosition(struct station *s, const rtxStatus_t *status)
{
    const uint8_t positionFlags = STATION_HAS_POSITION | STATION_HAS_ALTITUDE
                                | STATION_HAS_VELOCITY;

    s->latitude = status->M17_gnss.latitude;
    s->longitude = status->M17_gnss.longitude;
    s->valid = (uint8_t)((s->valid & ~positionFlags) | STATION_HAS_POSITION);

    if (status->M17_gnss.valid & M17_GNSS_ALTITUDE) {
        s->altitude = status->M17_gnss.altitude;
        s->valid |= STATION_HAS_ALTITUDE;
    }

    if (status->M17_gnss.valid & M17_GNSS_VELOCITY) {
        s->speed = status->M17_gnss.speed;
        s->course = (int16_t)(status->M17_gnss.bearing % 360);
        s->valid |= STATION_HAS_VELOCITY;
    }
}

void m17Stations_update(const rtxStatus_t *status, uint32_t now)
{
    const bool heard = (status->opMode == OPMODE_M17) && (status->lsfOk)
                    && (status->M17_src[0] != '\0');
    const bool fresh = (heard) && (status->M17_gnss.seq != lastSeq);
    struct station *s = NULL;

    // A transmission marks its station heard once, when it starts
    if ((heard) && ((!wasHeard) || (fresh)))
        s = stations_update(status->M17_src, STATION_CARRIER_M17, now);

    if ((s != NULL) && (fresh) && (status->M17_gnss.valid & M17_GNSS_POSITION))
        notePosition(s, status);

    // The meta text arrives a block at a time, after the start
    if ((heard) && (status->M17_meta_text[0] != '\0')) {
        s = stations_find(status->M17_src);
        if (s != NULL) {
            strncpy(s->text, status->M17_meta_text, sizeof(s->text) - 1);
            s->text[sizeof(s->text) - 1] = '\0';
        }
    }

    if (fresh)
        lastSeq = status->M17_gnss.seq;
    wasHeard = heard;
}
