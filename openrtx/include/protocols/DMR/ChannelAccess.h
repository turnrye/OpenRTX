/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_CHANNELACCESS_H
#define DMR_CHANNELACCESS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Polite channel access for a CSBK answer that is not time critical, ETSI TS
 * 102 361-1 clause 5.2.2.3, figure 5.36 (page 50): search for an idle channel
 * for up to T_IdleSrch and send as soon as it is idle; if it stays busy, wait
 * a random holdoff, T_Holdoff, and search again. The radio gives up after a
 * while: a busy channel then costs the answer, never someone else's call.
 *
 * Whether the channel is idle is the caller's to tell.
 */

/**
 * What to do about the answer now.
 */
enum dmrPoliteStep {
    DMR_POLITE_WAIT,    ///< Not yet: the channel is busy, or in a holdoff.
    DMR_POLITE_SEND,    ///< Send it now.
    DMR_POLITE_GIVE_UP, ///< The channel stayed busy for too long.
};

/**
 * State of a polite access attempt.
 */
struct dmrPoliteAccess {
    long long searchStart; ///< When the idle search started, ms.
    long long holdoffEnd;  ///< When the holdoff ends, ms.
    long long deadline;    ///< When to give up, ms.
    uint32_t random;       ///< Holdoff random state.
};

/**
 * Start trying to send an answer: an idle search starts at once.
 *
 * @param access: access state.
 * @param now: current time, ms.
 * @param seed: anything differing between radios and between attempts, such
 * as the time mixed with the radio's ID, for the holdoffs to differ.
 */
void dmrPolite_start(struct dmrPoliteAccess *access, const long long now,
                     const uint32_t seed);

/**
 * Tell what to do about the answer now, with the channel as it is. Called
 * periodically until it says to send or to give up.
 *
 * @param access: access state.
 * @param idle: the channel is idle.
 * @param now: current time, ms.
 * @return what to do.
 */
enum dmrPoliteStep dmrPolite_step(struct dmrPoliteAccess *access,
                                  const bool idle, const long long now);

#ifdef __cplusplus
}
#endif

#endif /* DMR_CHANNELACCESS_H */
