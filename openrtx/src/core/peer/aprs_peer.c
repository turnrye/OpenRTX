/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * A UI's APRS settings, kept on the radio as a record of storage kind
 * PEER_KIND_APRS (core/aprs_settings.h): read once the link is up and the
 * radio's store is ready, written back when they change.
 */

#include "core/aprs_settings.h"
#include "core/aprs_station.h"
#include "core/peer.h"
#include "core/state.h"
#include <errno.h>

/** The record's answer, at most */
#define REPLY_MS 300

int aprsStation_load(void)
{
    uint8_t rec[128];
    size_t len = sizeof(rec);

    if (!peer_linkUp() || !peer_synced())
        return -EAGAIN;

    // A radio whose store is not initialised holds none: the defaults stay
    const int ret = peer_store(false, PEER_KIND_APRS, 0, rec, &len, REPLY_MS);
    if ((ret == -ETIMEDOUT) || (ret == -EBUSY))
        return -EAGAIN;
    if (ret != 0)
        return (ret == -ENODEV) ? -ENOENT : ret;

    struct aprsSettings s;
    if (aprsSettings_decode(&s, rec, len) != 0)
        return -ENOENT;

    pthread_mutex_lock(&state_mutex);
    state.aprs = s;
    pthread_mutex_unlock(&state_mutex);
    return 0;
}

int aprsStation_save(void)
{
    uint8_t rec[128];

    if (!peer_linkUp())
        return -EAGAIN;

    pthread_mutex_lock(&state_mutex);
    size_t len = aprsSettings_encode(&state.aprs, rec, sizeof(rec));
    pthread_mutex_unlock(&state_mutex);
    if (len == 0)
        return -EINVAL;

    const int ret = peer_store(true, PEER_KIND_APRS, 0, rec, &len, REPLY_MS);
    return ((ret == -ETIMEDOUT) || (ret == -EBUSY)) ? -EAGAIN : ret;
}
