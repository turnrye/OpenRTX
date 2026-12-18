/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/dmr_dump.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t frame_t[DMR_VOICE_FRAME_LENGTH];

/*
 * The ring, allocated and freed by the reader's thread. The writer holds
 * ringMutex while it uses it, taken with a try so that it never waits: what
 * comes while the ring is freed is dropped.
 */
static frame_t *ring;
static pthread_mutex_t ringMutex = PTHREAD_MUTEX_INITIALIZER;
static uint32_t written;   // Frames kept since start, the writer's only
static uint32_t callFirst; // Index of the first frame of the last call

bool dmrDump_start(void)
{
    if (__atomic_load_n(&ring, __ATOMIC_ACQUIRE) != NULL)
        return true;

    frame_t *r = calloc(DMR_DUMP_FRAMES, sizeof(frame_t));
    if (r == NULL)
        return false;

    __atomic_store_n(&ring, r, __ATOMIC_RELEASE);
    return true;
}

void dmrDump_stop(void)
{
    pthread_mutex_lock(&ringMutex);
    frame_t *r = ring;
    __atomic_store_n(&ring, NULL, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&ringMutex);
    free(r);
}

bool dmrDump_started(void)
{
    return __atomic_load_n(&ring, __ATOMIC_ACQUIRE) != NULL;
}

void dmrDump_callStart(void)
{
    __atomic_store_n(&callFirst, __atomic_load_n(&written, __ATOMIC_ACQUIRE),
                     __ATOMIC_RELEASE);
}

void dmrDump_frames(const uint8_t *frames, unsigned count)
{
    if (__atomic_load_n(&ring, __ATOMIC_ACQUIRE) == NULL)
        return;
    if (pthread_mutex_trylock(&ringMutex) != 0)
        return;

    frame_t *r = ring;
    uint32_t w = __atomic_load_n(&written, __ATOMIC_RELAXED);
    for (unsigned i = 0; (r != NULL) && (i < count); i++) {
        memcpy(r[w % DMR_DUMP_FRAMES], &frames[i * DMR_VOICE_FRAME_LENGTH],
               DMR_VOICE_FRAME_LENGTH);
        w++;
        __atomic_store_n(&written, w, __ATOMIC_RELEASE);
    }

    pthread_mutex_unlock(&ringMutex);
}

uint32_t dmrDump_count(void)
{
    return __atomic_load_n(&written, __ATOMIC_ACQUIRE);
}

uint32_t dmrDump_callFirst(void)
{
    return __atomic_load_n(&callFirst, __ATOMIC_ACQUIRE);
}

bool dmrDump_read(uint32_t index, uint8_t frame[DMR_VOICE_FRAME_LENGTH])
{
    frame_t *r = __atomic_load_n(&ring, __ATOMIC_ACQUIRE);
    uint32_t w = __atomic_load_n(&written, __ATOMIC_ACQUIRE);
    if ((r == NULL) || (index >= w) || ((w - index) > DMR_DUMP_FRAMES))
        return false;

    memcpy(frame, r[index % DMR_DUMP_FRAMES], DMR_VOICE_FRAME_LENGTH);

    // The writer may have overwritten the slot while it was copied
    w = __atomic_load_n(&written, __ATOMIC_ACQUIRE);
    return (w - index) <= DMR_DUMP_FRAMES;
}
