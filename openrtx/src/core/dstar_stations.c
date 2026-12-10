/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/dstar_stations.h"
#include "core/stations.h"

#include <stdbool.h>
#include <string.h>

/* Whether the previous call heard a transmission, and from whom */
static bool wasHeard;
static char lastCall[sizeof(((rtxStatus_t *)0)->dstarRxMy)];

void dstarStations_update(const rtxStatus_t *status, uint32_t now)
{
    const bool heard = (status->opMode == OPMODE_DSTAR) && (status->lsfOk)
                    && (status->dstarRxMy[0] != '\0');

    // A transmission marks its station heard once, when it starts; a header
    // may start the next one before the lock goes
    const bool newCall = (!wasHeard)
                      || (strncmp(lastCall, status->dstarRxMy, sizeof(lastCall))
                          != 0);
    if ((heard) && (newCall)) {
        stations_update(status->dstarRxMy, STATION_CARRIER_DSTAR, now);
        memcpy(lastCall, status->dstarRxMy, sizeof(lastCall));
    }

    // The text message arrives in the slow data, after the start
    if ((heard) && (status->dstarRxText[0] != '\0')) {
        struct station *s = stations_find(status->dstarRxMy);
        if (s != NULL) {
            strncpy(s->text, status->dstarRxText, sizeof(s->text) - 1);
            s->text[sizeof(s->text) - 1] = '\0';
        }
    }

    wasHeard = heard;
}
