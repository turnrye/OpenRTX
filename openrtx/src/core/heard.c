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

/** A call as the rtx status describes it, in the terms of the list. */
struct call {
    const char *src; ///< Callsign of the source, or NULL
    const char *dst; ///< Callsign called, or NULL
    const char *via; ///< Repeater it came through, or NULL
    uint32_t srcId;  ///< DMR or P25 source, 0 for a callsign
    uint32_t dstId;  ///< DMR or P25 destination
    bool group;      ///< To a talkgroup
};

/**
 * Find the call an rtx status receives, in the fields of its mode.
 *
 * @param st: rtx status.
 * @param c: filled with the call.
 * @return false if the mode has no call there.
 */
static bool callOf(const rtxStatus_t *st, struct call *c)
{
    memset(c, 0, sizeof(*c));

    switch (st->opMode) {
        case OPMODE_M17:
            c->src = st->M17_src;
            c->dst = st->M17_dst;
            return st->lsfOk;
        case OPMODE_DMR:
            c->srcId = st->dmrRxSrcId;
            c->dstId = st->dmrRxDstId;
            c->group = st->dmrRxGroupCall;
            return (st->dmrLcValid != 0) && (c->srcId != 0);
        case OPMODE_P25:
            c->srcId = st->P25_SrcId;
            c->dstId = st->P25_DstId;
            c->group = st->p25RxGroupCall;
            return st->lsfOk && (c->srcId != 0);
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            c->src = st->dstarRxMy;
            c->dst = st->dstarRxUr;
            c->via = st->dstarRxRpt1;
            return st->lsfOk;
#endif
        default:
            return false;
    }
}

/**
 * Name the station of a call: its callsign, or its ID in decimal.
 *
 * @param c: call.
 * @param call: HEARD_CALL_LEN bytes written.
 */
static void stationOf(const struct call *c, char *call)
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

void heard_update(const rtxStatus_t *status, uint32_t now)
{
    char station[HEARD_CALL_LEN];
    struct call c;

    if (!callOf(status, &c)) {
        wasActive = false;
        return;
    }

    stationOf(&c, station);
    if (station[0] == '\0')
        return;

    /* A call starts when none was received, or another station speaks */
    const uint8_t mode = status->opMode;
    const bool start = !wasActive || (lastMode != mode)
                    || (strcmp(lastCall, station) != 0);
    struct heardEntry *e = start ? front(mode, station) : &entries[0];

    if (start)
        e->calls++;
    e->time = now;
    e->srcId = c.srcId;
    e->dstId = c.dstId;
    e->group = c.group;
    e->receiver = status->rxReceiver;
    sniprintf(e->dst, sizeof(e->dst), "%.*s", HEARD_CALL_LEN - 1,
              (c.dst != NULL) ? c.dst : "");
    sniprintf(e->via, sizeof(e->via), "%.*s", HEARD_CALL_LEN - 1,
              (c.via != NULL) ? c.via : "");

    wasActive = true;
    lastMode = mode;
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
