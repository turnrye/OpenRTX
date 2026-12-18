/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Receiver.h"
#include "protocols/DMR/LinkControl.h"
#include "core/dmr_debug.h"

/*
 * How long a call is held after its last burst before it is considered over,
 * in milliseconds. Voice bursts on the received slot are 60ms apart, so this
 * rides out a few corrupted bursts without keeping the call on screen after
 * the carrier is gone.
 */
#define RX_HOLD_TIMEOUT 500

/* Why a call ended, for the log, indexed by enum dmrCallEnd. */
static const char *const END_REASONS[] = {
    [DMR_END_TERMINATOR] = "terminator",
    [DMR_END_TIMEOUT] = "timeout",
    [DMR_END_NO_VOICE_SYNC] = "no voice sync",
    [DMR_END_CARRIER_LOST] = "carrier lost",
    [DMR_END_CHANNEL_CHANGED] = "channel changed",
    [DMR_END_TRANSMITTING] = "transmitting",
};

void dmrRx_reset(struct dmrReceiver *rx, const struct dmrRxFilter *filter)
{
    dmrCall_reset(&rx->call);
    rx->filter = *filter;
}

void dmrRx_setFilter(struct dmrReceiver *rx, const struct dmrRxFilter *filter)
{
    rx->filter = *filter;
}

/**
 * Check that a burst's link control is a voice call's.
 *
 * @param burst: burst that should carry a link control.
 * @return true for the link control of a group or private voice call.
 */
static bool isVoiceLc(const struct dmrBurst *burst)
{
    if (burst->length < DMR_BURST_LC_LENGTH)
        return false;

    struct dmrVoiceCall call;
    if (dmr_parseVoiceLc(burst->data, &call) == false) {
        dmrDebug_log(DMR_DBG_LC, "lc: ignored, FLCO %02X",
                     dmr_lcOpcode(burst->data));
        return false;
    }

    return true;
}

/**
 * Take the link control of a voice header or of a superframe's embedded
 * signalling: start the call it describes, or keep the one in progress.
 *
 * @param rx: receiver state.
 * @param burst: burst carrying the link control.
 * @param now: current time, ms.
 * @return DMR_RX_FOLLOW for a new call, else DMR_RX_NONE.
 */
static enum dmrRxAction takeCallLc(struct dmrReceiver *rx,
                                   const struct dmrBurst *burst,
                                   const long long now)
{
    if (isVoiceLc(burst) == false)
        return DMR_RX_NONE;

    enum dmrCallChange change = dmrCall_takeLc(
        &rx->call, burst->data, burst->colorCode, &rx->filter, now);
    if (change != DMR_CALL_STARTED)
        return DMR_RX_NONE;

    const struct dmrVoiceCall *call = &rx->call.call;
    dmrDebug_log(DMR_DBG_INFO, "call: from %lu to %s %lu, color code %u%s",
                 (unsigned long)call->srcId, call->groupCall ? "TG" : "ID",
                 (unsigned long)call->dstId, burst->colorCode,
                 call->encrypted ? ", encrypted" : "");

    return DMR_RX_FOLLOW;
}

/**
 * Take a terminator: end the call in progress if the terminator is its own.
 *
 * @param rx: receiver state.
 * @param burst: the terminator burst.
 * @return DMR_RX_END if it ends the call, else DMR_RX_NONE.
 */
static enum dmrRxAction takeTerminator(struct dmrReceiver *rx,
                                       const struct dmrBurst *burst)
{
    if ((isVoiceLc(burst) == false) || (rx->call.active == false))
        return DMR_RX_NONE;

    if (dmrCall_takeTerminator(&rx->call, burst->data) != DMR_CALL_ENDED)
        return DMR_RX_NONE;

    return DMR_RX_END;
}

/**
 * Take a voice burst: it keeps the call in progress going.
 *
 * @param rx: receiver state.
 * @param now: current time, ms.
 * @return DMR_RX_PLAY if it belongs to the call and the call is not encrypted,
 * which is not played, as in OpenGD77; else DMR_RX_NONE.
 */
static enum dmrRxAction takeVoice(struct dmrReceiver *rx, const long long now)
{
    if (dmrCall_takeVoice(&rx->call, now) == false)
        return DMR_RX_NONE;

    if (rx->call.call.encrypted)
        return DMR_RX_NONE;

    return DMR_RX_PLAY;
}

enum dmrRxAction dmrRx_takeBurst(struct dmrReceiver *rx,
                                 const struct dmrBurst *burst,
                                 const long long now)
{
    /*
     * Before the baseband locks, and unless a call is being followed, what it
     * hears is mostly noise: only the bursts of a transmission it locked to
     * count.
     */
    if ((burst->crcOk == false) || (burst->locked == false))
        return DMR_RX_NONE;

    switch (burst->kind) {
        case DMR_BURST_DATA:
            if (burst->dataType == DMR_DATA_VOICE_HEADER)
                return takeCallLc(rx, burst, now);

            if (burst->dataType == DMR_DATA_TERMINATOR)
                return takeTerminator(rx, burst);

            return DMR_RX_NONE;

        case DMR_BURST_EMBEDDED_LC:
            return takeCallLc(rx, burst, now);

        case DMR_BURST_VOICE_SYNC:
        case DMR_BURST_VOICE:
            return takeVoice(rx, now);
    }

    return DMR_RX_NONE;
}

bool dmrRx_expired(const struct dmrReceiver *rx, const long long now)
{
    return dmrCall_expired(&rx->call, now, RX_HOLD_TIMEOUT);
}

void dmrRx_endCall(struct dmrReceiver *rx, const enum dmrCallEnd reason)
{
    rx->call.active = false;
    dmrDebug_log(DMR_DBG_INFO, "call: ended, %s", END_REASONS[reason]);
}
