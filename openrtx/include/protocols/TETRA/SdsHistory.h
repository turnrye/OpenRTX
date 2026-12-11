/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_SDS_HISTORY_H
#define TETRA_SDS_HISTORY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The last SDS-TL transfer received, to tell a new message from one sent
 * again. A sender that hears no delivery report sends the same transfer
 * again, with the same message reference (EN 300 392-2, clause 29): the
 * receiver acknowledges it again but shows it only once. Each new message
 * from a sender takes the next reference, so the last one is enough.
 */
struct tetraSdsHistory {
    uint32_t src; ///< Sender of the last transfer.
    uint8_t ref;  ///< Its message reference.
    bool valid;   ///< A transfer was received.
};

/**
 * Forget every transfer received.
 *
 * @param history: the history.
 */
void tetraSdsHistory_reset(struct tetraSdsHistory *history);

/**
 * Take in an SDS-TL transfer received.
 *
 * @param history: the history.
 * @param src: its sender.
 * @param ref: its message reference.
 * @return true if it repeats the last transfer received, false for a new
 * message.
 */
bool tetraSdsHistory_repeated(struct tetraSdsHistory *history,
                              const uint32_t src, const uint8_t ref);

#ifdef __cplusplus
}
#endif

#endif /* TETRA_SDS_HISTORY_H */
