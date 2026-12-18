/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_CSBKSERVICE_H
#define DMR_CSBKSERVICE_H

#include "protocols/DMR/CallControl.h"
#include "protocols/DMR/Csbk.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The signalling services radios offer one another with single CSBKs: the
 * radio check, which tells whether a radio is on and in range, the call
 * alert, which asks its user to call back, and the emergency alarm, which
 * tells a group, or a radio, that its sender is in an emergency. Their PDUs
 * are those of Csbk.h, enum dmrSignalCsbko.
 *
 * A radio check of this radio is answered and a call alert to it is
 * acknowledged, with the request's feature set. An emergency alarm has no
 * answer on a conventional channel: RadioFoundry's dmr-emergency.md, section
 * 2, found none to verify, and none is sent.
 *
 * A request of this radio's is sent, and sent again while no answer comes,
 * the way ETSI TS 102 361-2 clause 5.2.2.3.1 (page 44) has a UU_V_Req sent:
 * each try waits T_AckWait for the answer, and the tries stop at
 * N_CSBKRetry retries (annex A, page 85). An emergency alarm is sent a few
 * times, a while apart, for want of an answer to wait for.
 */

/**
 * A signalling service.
 */
enum dmrService {
    DMR_SERVICE_NONE,            ///< No service.
    DMR_SERVICE_RADIO_CHECK,     ///< Radio check.
    DMR_SERVICE_CALL_ALERT,      ///< Call alert.
    DMR_SERVICE_EMERGENCY_ALARM, ///< Emergency alarm.
};

/**
 * What a received signalling PDU asks of this radio.
 */
enum dmrServiceAsk {
    DMR_SERVICE_ASKS_NOTHING, ///< Not for this radio, or an answer.
    DMR_SERVICE_ASKS_ANSWER,  ///< A radio check of it: answer.
    DMR_SERVICE_ASKS_ALERT,   ///< A call alert to it: tell, acknowledge.
    DMR_SERVICE_ASKS_ALARM,   ///< An emergency alarm it hears: tell.
};

/**
 * How a request of this radio's went.
 */
enum dmrServiceResult {
    DMR_SERVICE_IDLE,        ///< Nothing was asked.
    DMR_SERVICE_RUNNING,     ///< Being sent, or waiting for its answer.
    DMR_SERVICE_ANSWERED,    ///< The target answered.
    DMR_SERVICE_REFUSED,     ///< The target refused it: NACK_Rsp.
    DMR_SERVICE_SENT,        ///< Every try went out: the alarm, unanswered.
    DMR_SERVICE_NO_ANSWER,   ///< Every try went out, none was answered.
    DMR_SERVICE_NOT_SENT,    ///< A try could not go out.
    DMR_SERVICE_NO_REPEATER, ///< The repeater did not wake up for a try.
};

/**
 * A request of this radio's.
 */
struct dmrServiceRequest {
    long long next;               ///< When the next try is due, ms.
    uint32_t dstId;               ///< Station or group it is for.
    uint32_t ownId;               ///< The radio's DMR ID.
    enum dmrService service;      ///< Which service.
    enum dmrServiceResult result; ///< How it went so far.
    uint8_t tries;                ///< Tries sent.
    bool groupTarget;             ///< Emergency alarm only: to a group.
};

/**
 * Tell what a received signalling PDU asks of this radio. A radio check or a
 * call alert is for it when addressed to it; an emergency alarm when
 * addressed to it, to every radio, or to a group it listens to, which is
 * every group when it takes every call. What the radio sent itself, coming
 * back through a repeater, asks nothing.
 *
 * @param sig: the PDU.
 * @param filter: the calls the radio takes, and its DMR ID, 0 if none.
 * @return what it asks.
 */
enum dmrServiceAsk dmrService_classify(const struct dmrSignal *sig,
                                       const struct dmrRxFilter *filter);

/**
 * Build the answer to a radio check, or the acknowledgement of a call alert:
 * from this radio to the station that asked, with the request's feature set.
 *
 * @param request: a radio check or a call alert.
 * @param ownId: the radio's DMR ID.
 * @param block: destination, DMR_CSBK_LENGTH octets.
 */
void dmrService_buildAnswer(const struct dmrSignal *request,
                            const uint32_t ownId, uint8_t *block);

/**
 * Start a request: its first try is due at once. A radio check or a call
 * alert goes to a radio, an emergency alarm to a group or a radio.
 *
 * @param req: request state.
 * @param service: the service, not DMR_SERVICE_NONE.
 * @param dstId: station or group it is for.
 * @param groupTarget: emergency alarm only, dstId is a group.
 * @param ownId: the radio's DMR ID.
 * @param now: current time, ms.
 */
void dmrServiceRequest_start(struct dmrServiceRequest *req,
                             const enum dmrService service,
                             const uint32_t dstId, const bool groupTarget,
                             const uint32_t ownId, const long long now);

/**
 * Tell whether a try of the request is due. A request whose last try was
 * waited out ends here: unanswered, or for an alarm, sent.
 *
 * @param req: request state.
 * @param now: current time, ms.
 * @return true if a try is to be sent.
 */
bool dmrServiceRequest_due(struct dmrServiceRequest *req, const long long now);

/**
 * Build the CSBK a try of the request sends, under Motorola's feature set.
 *
 * @param req: request state.
 * @param block: destination, DMR_CSBK_LENGTH octets.
 */
void dmrServiceRequest_build(const struct dmrServiceRequest *req,
                             uint8_t *block);

/**
 * Note that a try went out: the wait for its answer, or for the next alarm,
 * starts.
 *
 * @param req: request state.
 * @param now: current time, ms.
 */
void dmrServiceRequest_sent(struct dmrServiceRequest *req, const long long now);

/**
 * End the request, a try having failed to go out.
 *
 * @param req: request state.
 * @param error: why, a negative error code: -EHOSTUNREACH for a repeater
 * that did not wake up, DMR_SERVICE_NO_REPEATER; any other gives
 * DMR_SERVICE_NOT_SENT.
 */
void dmrServiceRequest_fail(struct dmrServiceRequest *req, const int error);

/**
 * Take a received CSBK, if it answers the request: an acknowledgement, or a
 * NACK_Rsp refusing it, from the station asked to this radio.
 *
 * @param req: request state.
 * @param csbk: the CSBK.
 * @return true if it answered the request, which then ends.
 */
bool dmrServiceRequest_take(struct dmrServiceRequest *req,
                            const struct dmrCsbk *csbk);

#ifdef __cplusplus
}
#endif

#endif /* DMR_CSBKSERVICE_H */
