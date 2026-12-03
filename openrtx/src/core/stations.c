/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/stations.h"
#include "hwconfig.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#ifndef CONFIG_STATIONS_MAX
#define CONFIG_STATIONS_MAX 32
#endif

#if CONFIG_STATIONS_MAX > 255
#error "Station slots are indexed with a byte"
#endif

/* Records sit in fixed slots, a free one has an empty callsign. order[]
 * lists the slots in use newest first, so hearing a station again moves a
 * byte rather than a record. */
static struct station *slots;
static uint8_t order[CONFIG_STATIONS_MAX];
static size_t count;

static int indexOf(const char *call)
{
    for (size_t i = 0; i < count; i++) {
        if (strcasecmp(slots[order[i]].call, call) == 0)
            return (int)i;
    }

    return -1;
}

static void removeAt(size_t i)
{
    slots[order[i]].call[0] = '\0';
    memmove(&order[i], &order[i + 1], count - i - 1);
    count--;
}

static uint8_t freeSlot(void)
{
    uint8_t i = 0;

    while (slots[i].call[0] != '\0')
        i++;

    return i;
}

int stations_init(void)
{
    free(slots);
    count = 0;

    slots = calloc(CONFIG_STATIONS_MAX, sizeof(*slots));
    if (slots == NULL)
        return -ENOMEM;

    return 0;
}

void stations_terminate(void)
{
    free(slots);
    slots = NULL;
    count = 0;
}

struct station *stations_update(const char *call, uint8_t carrier, uint32_t now)
{
    if ((slots == NULL) || (call == NULL) || (call[0] == '\0')
        || (strlen(call) >= STATION_CALL_LEN))
        return NULL;

    uint8_t slot;
    int i = indexOf(call);

    if (i >= 0) {
        slot = order[i];
        memmove(&order[1], &order[0], (size_t)i);
    } else {
        // A full registry gives up its oldest record
        if (count == CONFIG_STATIONS_MAX)
            removeAt(count - 1);

        slot = freeSlot();
        memset(&slots[slot], 0, sizeof(slots[slot]));
        strcpy(slots[slot].call, call);
        memmove(&order[1], &order[0], count);
        count++;
    }

    order[0] = slot;

    struct station *rec = &slots[slot];
    rec->carrier = carrier;
    rec->carriers |= (uint8_t)(1u << carrier);
    rec->lastHeard = now;

    return rec;
}

void stations_remove(const char *call)
{
    int i = (call != NULL) ? indexOf(call) : -1;
    if (i >= 0)
        removeAt((size_t)i);
}

void stations_expire(uint32_t now, uint32_t maxAge)
{
    // Oldest last, so trimming from the end is enough
    while ((count > 0) && ((now - slots[order[count - 1]].lastHeard) > maxAge))
        removeAt(count - 1);
}

struct station *stations_find(const char *call)
{
    int i = (call != NULL) ? indexOf(call) : -1;
    return (i >= 0) ? &slots[order[i]] : NULL;
}

size_t stations_count(void)
{
    return count;
}

const struct station *stations_get(size_t idx)
{
    return (idx < count) ? &slots[order[idx]] : NULL;
}
