/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_RECEIVER_H
#define DMR_RECEIVER_H

#include "protocols/DMR/Burst.h"
#include "protocols/DMR/CallControl.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Receiving DMR voice calls from the bursts a baseband hands over: a voice
 * header, or the embedded link control of a superframe joined part way
 * through, starts a call; its voice bursts keep it going and are played
 * unless it is encrypted; its terminator ends it, and so does a silence. The
 * baseband is told what each burst means for it: get the voice decode ready
 * for a new call, stop following the call, or hand a voice payload over.
 *
 * The baseband reports the end of a call it can no longer follow, such as on
 * a lost sync, through dmrRx_endCall().
 */

/**
 * State of the reception.
 */
struct dmrReceiver {
    struct dmrRxCall call;     ///< The call being received.
    struct dmrRxFilter filter; ///< Which calls are taken.
};

/**
 * Start receiving afresh, with no call.
 *
 * @param rx: receiver state.
 * @param filter: which calls to take.
 */
void dmrRx_reset(struct dmrReceiver *rx, const struct dmrRxFilter *filter);

/**
 * Change which calls are taken, from the next call on.
 *
 * @param rx: receiver state.
 * @param filter: which calls to take.
 */
void dmrRx_setFilter(struct dmrReceiver *rx, const struct dmrRxFilter *filter);

/**
 * Take a received burst. Bursts that failed the baseband's check, or that
 * came before it locked to a transmission, are left out, as are link controls
 * of anything but a voice call.
 *
 * @param rx: receiver state.
 * @param burst: the burst.
 * @param now: current time, ms.
 * @return what the baseband is to do: DMR_RX_FOLLOW for a new call,
 * DMR_RX_END when its terminator ends the call, DMR_RX_PLAY for a voice burst
 * of the call to be played, DMR_RX_NONE otherwise.
 */
enum dmrRxAction dmrRx_takeBurst(struct dmrReceiver *rx,
                                 const struct dmrBurst *burst,
                                 const long long now);

/**
 * Tell whether the call in progress has had no burst for too long, as when a
 * transmission stops without a terminator. The baseband then ends it.
 *
 * @param rx: receiver state.
 * @param now: current time, ms.
 * @return true if a call is in progress and it is over.
 */
bool dmrRx_expired(const struct dmrReceiver *rx, const long long now);

/**
 * End the call being received.
 *
 * @param rx: receiver state.
 * @param reason: why it ended.
 */
void dmrRx_endCall(struct dmrReceiver *rx, const enum dmrCallEnd reason);

#ifdef __cplusplus
}
#endif

#endif /* DMR_RECEIVER_H */
