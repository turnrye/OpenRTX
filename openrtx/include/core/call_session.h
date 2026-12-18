/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CALL_SESSION_H
#define CALL_SESSION_H

#include "core/datatypes.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A private call session: for a while, the radio talks to one station, the
 * peer, instead of its talkgroup. It is a volatile state stacked on the
 * destination in the settings, which it never changes: when it ends, the
 * radio is back on its talkgroup.
 *
 * The session knows nothing of the protocols. The peer is text in the format
 * of its operating mode, a P25 unit ID or a DMR ID in decimal, an M17
 * callsign. What the operating mode hears comes in as a struct callActivity
 * the UI builds from the rtx status each tick.
 *
 * A session ends when the hang time passes without a transmission of ours or
 * of the peer: the timer restarts at the end of each. It also ends when the
 * operating mode or the receive frequency changes. Ending it is a local
 * change: there is no call setup or teardown on air, the peer is not told.
 *
 * Time is passed in, in milliseconds, so the module has no globals.
 */

/** Bytes of a peer: a 9 character callsign, or a P25 or DMR ID, and NUL. */
#define CALL_PEER_LEN 10

/**
 * How a session began.
 */
enum callOrigin {
    CALL_ORIGIN_NONE = 0, ///< No session
    CALL_ORIGIN_DIALLED,  ///< The user chose the peer
    CALL_ORIGIN_RECEIVED, ///< The peer called us
};

/**
 * What a call to the session functions did.
 */
enum callEvent {
    CALL_EVENT_NONE = 0, ///< Nothing changed
    CALL_EVENT_BEGAN,    ///< A session began
    CALL_EVENT_PEER,     ///< The session moved to another peer
    CALL_EVENT_ENDED,    ///< The session ended
};

/**
 * What the operating mode reports, each tick.
 */
struct callActivity {
    const char *rxPeer; ///< Caller of the directed call heard, NUL-terminated
    uint16_t rxSeq;     ///< Bumped on each new directed call to us
    bool rxActive;      ///< A directed call to us is being received
    bool txActive;      ///< We are transmitting
};

/**
 * A private call session.
 */
struct callSession {
    long long since;          ///< Tick the hang time runs from
    freq_t rxFrequency;       ///< Receive frequency of the session
    char peer[CALL_PEER_LEN]; ///< Far station, or the last one, or empty
    uint16_t rxSeq;           ///< Last directed call seen
    uint8_t mode;             ///< Operating mode of the peer
    uint8_t origin   : 2;     ///< enum callOrigin
    uint8_t busy     : 1;     ///< Timer held: we or the peer transmit
    uint8_t seqKnown : 1;     ///< rxSeq holds a value seen
    uint8_t _unused  : 4;
};

/**
 * Begin a session, or move the one running to another peer. The hang time
 * starts over.
 *
 * @param s: session.
 * @param mode: operating mode of the peer.
 * @param rxFrequency: receive frequency the session belongs to.
 * @param peer: far station, in the format of the mode.
 * @param origin: CALL_ORIGIN_DIALLED or CALL_ORIGIN_RECEIVED.
 * @param now: current time, in ms.
 * @return CALL_EVENT_BEGAN, CALL_EVENT_PEER for another peer, or
 * CALL_EVENT_NONE for the peer of the session running.
 */
enum callEvent callSession_begin(struct callSession *s, uint8_t mode,
                                 freq_t rxFrequency, const char *peer,
                                 enum callOrigin origin, long long now);

/**
 * End the session. Its peer stays, as the last one called.
 *
 * @param s: session.
 * @return CALL_EVENT_ENDED, or CALL_EVENT_NONE without a session.
 */
enum callEvent callSession_end(struct callSession *s);

/**
 * Tell whether a session is up.
 *
 * @param s: session.
 * @return true while it is.
 */
bool callSession_active(const struct callSession *s);

/**
 * Follow the radio, once a tick: hold the timer while we or the peer
 * transmit, end the session at the hang time or when the radio leaves its
 * mode or frequency, and latch a session on a new directed call to us.
 *
 * A call latches on its first tick, an edge of the activity's sequence
 * number, never on its level: the session survives the gaps between overs.
 * A call heard while a session runs never takes it over.
 *
 * @param s: session.
 * @param mode: operating mode of the radio.
 * @param rxFrequency: receive frequency of the radio.
 * @param hangMs: hang time, in ms.
 * @param latchAllowed: a directed call to us may begin a session.
 * @param a: what the operating mode reports.
 * @param now: current time, in ms.
 * @return CALL_EVENT_BEGAN, CALL_EVENT_ENDED or CALL_EVENT_NONE.
 */
enum callEvent callSession_update(struct callSession *s, uint8_t mode,
                                  freq_t rxFrequency, uint32_t hangMs,
                                  bool latchAllowed,
                                  const struct callActivity *a, long long now);

/**
 * Get the time left before the session ends.
 *
 * @param s: session.
 * @param hangMs: hang time, in ms.
 * @param now: current time, in ms.
 * @return the time left in ms; the whole hang time while the timer is held,
 * 0 without a session.
 */
uint32_t callSession_remaining(const struct callSession *s, uint32_t hangMs,
                               long long now);

#ifdef __cplusplus
}
#endif

#endif /* CALL_SESSION_H */
