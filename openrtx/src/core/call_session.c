/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/call_session.h"

#include <string.h>

enum callEvent callSession_begin(struct callSession *s, uint8_t mode,
                                 freq_t rxFrequency, const char *peer,
                                 enum callOrigin origin, long long now)
{
    const bool active = callSession_active(s);
    const bool samePeer = active && (s->mode == mode)
                       && (strncmp(s->peer, peer, CALL_PEER_LEN) == 0);

    s->since = now;
    s->rxFrequency = rxFrequency;
    s->mode = mode;
    s->origin = origin;
    s->busy = 0;
    strncpy(s->peer, peer, CALL_PEER_LEN - 1);
    s->peer[CALL_PEER_LEN - 1] = '\0';

    if (samePeer)
        return CALL_EVENT_NONE;

    return active ? CALL_EVENT_PEER : CALL_EVENT_BEGAN;
}

enum callEvent callSession_end(struct callSession *s)
{
    if (!callSession_active(s))
        return CALL_EVENT_NONE;

    /* The peer stays, as the last one, for the user to call back. */
    s->origin = CALL_ORIGIN_NONE;
    s->busy = 0;
    return CALL_EVENT_ENDED;
}

bool callSession_active(const struct callSession *s)
{
    return s->origin != CALL_ORIGIN_NONE;
}

/**
 * Note the directed call the activity reports, and tell whether it is a new
 * one: its sequence number moved on while it is being received. The first
 * number seen counts as new only while its call is being received.
 *
 * @param s: session.
 * @param a: what the operating mode reports.
 * @return true for a new call.
 */
static bool newCall(struct callSession *s, const struct callActivity *a)
{
    const bool moved = (s->seqKnown == 0) || (a->rxSeq != s->rxSeq);

    s->rxSeq = a->rxSeq;
    s->seqKnown = 1;
    return moved && a->rxActive;
}

enum callEvent callSession_update(struct callSession *s, uint8_t mode,
                                  freq_t rxFrequency, uint32_t hangMs,
                                  bool latchAllowed,
                                  const struct callActivity *a, long long now)
{
    const bool fresh = newCall(s, a);

    if (!callSession_active(s)) {
        if (!fresh || !latchAllowed || (a->rxPeer[0] == '\0'))
            return CALL_EVENT_NONE;

        callSession_begin(s, mode, rxFrequency, a->rxPeer, CALL_ORIGIN_RECEIVED,
                          now);
        s->busy = 1;
        return CALL_EVENT_BEGAN;
    }

    if ((mode != s->mode) || (rxFrequency != s->rxFrequency))
        return callSession_end(s);

    /* Another station calling us does not hold the timer: only the peer. */
    const bool peerTalks = a->rxActive
                        && (strncmp(a->rxPeer, s->peer, CALL_PEER_LEN) == 0);
    if (a->txActive || peerTalks) {
        s->busy = 1;
        return CALL_EVENT_NONE;
    }

    if (s->busy) {
        s->busy = 0;
        s->since = now;
    }

    if ((now - s->since) >= (long long)hangMs)
        return callSession_end(s);

    return CALL_EVENT_NONE;
}

uint32_t callSession_remaining(const struct callSession *s, uint32_t hangMs,
                               long long now)
{
    if (!callSession_active(s))
        return 0;
    if (s->busy)
        return hangMs;

    const long long elapsed = now - s->since;
    if (elapsed >= (long long)hangMs)
        return 0;

    return hangMs - (uint32_t)elapsed;
}
