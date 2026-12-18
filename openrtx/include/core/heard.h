/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef HEARD_H
#define HEARD_H

#include "rtx/rtx.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The stations heard, newest first: one entry per station and mode, with
 * the last call it made, when, and how many calls it made. A station is its
 * callsign, or its DMR or P25 ID in decimal. Fed once per UI loop with the
 * rtx status, where the operating mode keeps the call it receives; kept in
 * RAM only, from boot. UI thread only.
 */

/** Most stations kept; the oldest goes when a new one comes. */
#ifndef CONFIG_HEARD_MAX
#define CONFIG_HEARD_MAX 16
#endif

/** Bytes of a station or a destination, with the NUL. */
#define HEARD_CALL_LEN 11

/** A station heard. */
struct heardEntry {
    uint32_t time;             ///< Last heard, in seconds
    uint32_t srcId;            ///< DMR or P25 ID, 0 for a callsign
    uint32_t dstId;            ///< DMR or P25 destination of its last call
    uint16_t calls;            ///< Calls heard from it
    uint8_t mode;              ///< Operating mode it was heard in
    uint8_t receiver;          ///< Receiver that heard it, as rxReceiver
    uint8_t group : 1;         ///< Its last call was to a talkgroup
    uint8_t       : 7;
    char call[HEARD_CALL_LEN]; ///< Callsign, or its ID in decimal
    char dst[HEARD_CALL_LEN];  ///< M17 destination or D-STAR UR, or empty
    char via[HEARD_CALL_LEN];  ///< D-STAR RPT1 it came through, or empty
};

/**
 * Follow the call the radio receives: a new call puts its station first,
 * counted once; while it lasts, the station stays heard now.
 *
 * @param status: rtx status of the receiver.
 * @param now: current time, in seconds.
 */
void heard_update(const rtxStatus_t *status, uint32_t now);

/**
 * Forget every station.
 */
void heard_clear(void);

/**
 * Get the number of stations heard.
 *
 * @return the number of entries.
 */
size_t heard_count(void);

/**
 * Get a station by position, newest first.
 *
 * @param idx: position.
 * @return the entry, or NULL if out of range.
 */
const struct heardEntry *heard_get(size_t idx);

#ifdef __cplusplus
}
#endif

#endif /* HEARD_H */
