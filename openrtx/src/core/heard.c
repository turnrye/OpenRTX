/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/heard.h"
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static struct heardEntry entries[CONFIG_HEARD_MAX];
static size_t count;

/* The call followed: whether one was received, and from which station */
static bool wasActive;
static uint8_t lastMode;
static char lastCall[HEARD_CALL_LEN];

/**
 * Name the station of a call: its callsign, or its ID in decimal.
 *
 * @param c: call.
 * @param call: HEARD_CALL_LEN bytes written.
 */
static void stationOf(const struct callInfo *c, char *call)
{
    if (c->srcId != 0)
        sniprintf(call, HEARD_CALL_LEN, "%lu", (unsigned long)c->srcId);
    else
        sniprintf(call, HEARD_CALL_LEN, "%.*s", HEARD_CALL_LEN - 1, c->src);
}

/**
 * Get the entry of a station, moved first; a new one takes the place of
 * the oldest when the list is full.
 *
 * @param mode: operating mode.
 * @param call: station.
 * @return the entry, its fields other than mode and call left as they were
 * or zeroed for a new one.
 */
static struct heardEntry *front(uint8_t mode, const char *call)
{
    size_t at = count;
    struct heardEntry e;

    for (size_t i = 0; i < count; i++) {
        if ((entries[i].mode == mode) && (strcmp(entries[i].call, call) == 0))
            at = i;
    }

    if (at < count) {
        e = entries[at];
    } else {
        memset(&e, 0, sizeof(e));
        e.mode = mode;
        memcpy(e.call, call, HEARD_CALL_LEN);
        if (count < CONFIG_HEARD_MAX)
            count++;
        at = count - 1;
    }

    memmove(&entries[1], &entries[0], at * sizeof(*entries));
    entries[0] = e;
    return &entries[0];
}

void heard_update(const struct callInfo *call, uint32_t now)
{
    char station[HEARD_CALL_LEN];
    const bool active = (call->mode != OPMODE_NONE) && call->active;

    if (!active) {
        wasActive = false;
        return;
    }

    stationOf(call, station);
    if (station[0] == '\0')
        return;

    /* A call starts when none was received, or another station speaks */
    const bool start = !wasActive || (lastMode != call->mode)
                    || (strcmp(lastCall, station) != 0);
    struct heardEntry *e = start ? front(call->mode, station) : &entries[0];

    if (start)
        e->calls++;
    e->time = now;
    e->srcId = call->srcId;
    e->dstId = call->dstId;
    e->group = call->group;
    sniprintf(e->dst, sizeof(e->dst), "%.*s", HEARD_CALL_LEN - 1, call->dst);

    wasActive = true;
    lastMode = call->mode;
    memcpy(lastCall, station, sizeof(lastCall));
}

void heard_clear(void)
{
    count = 0;
    wasActive = false;
}

size_t heard_count(void)
{
    return count;
}

const struct heardEntry *heard_get(size_t idx)
{
    return (idx < count) ? &entries[idx] : NULL;
}
