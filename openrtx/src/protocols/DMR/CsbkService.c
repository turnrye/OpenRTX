/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/CsbkService.h"
#include <errno.h>
#include <string.h>

/*
 * The default All Unit ID, the address of every radio: ETSI TS 102 361-1
 * annex A, as ETSI TS 102 361-2 clause 5.3.2 (page 50) uses it.
 */
#define DMR_ALL_UNITS 0xFFFFFF

/*
 * T_AckWait, in milliseconds: the MS designer's choice, ETSI TS 102 361-2
 * annex A (page 85). The 360 ms it recommends for UU_Ans_Rsp is too short
 * for an answer that waits for the channel to fall idle and crosses a
 * repeater twice, as RadioFoundry found: its 1.5 s is taken.
 */
#define DMR_SERVICE_ANSWER_WAIT 1500

/*
 * Tries of a radio check or call alert: the first and N_CSBKRetry retries,
 * annex A (page 85) leaving N_CSBKRetry to the application.
 */
#define DMR_SERVICE_TRIES 3

/*
 * Tries of an emergency alarm and the time between them, in milliseconds:
 * RadioFoundry's defaults, dmr-emergency.md section 2.
 */
#define DMR_ALARM_TRIES 3
#define DMR_ALARM_GAP 1000

/**
 * Tell whether an emergency alarm is for a group the radio listens to, or
 * for the radio itself.
 */
static bool hearsAlarm(const struct dmrSignal *sig,
                       const struct dmrRxFilter *filter)
{
    if (sig->groupTarget == false)
        return sig->dstId == filter->ownId;

    return filter->promiscuous || (sig->dstId == filter->talkgroup)
        || (sig->dstId == DMR_ALL_UNITS);
}

enum dmrServiceAsk dmrService_classify(const struct dmrSignal *sig,
                                       const struct dmrRxFilter *filter)
{
    if ((filter->ownId == 0) || (sig->srcId == filter->ownId))
        return DMR_SERVICE_ASKS_NOTHING;

    bool toUs = (sig->dstId == filter->ownId);

    switch (sig->kind) {
        case DMR_SIGNAL_RADIO_CHECK:
            return toUs ? DMR_SERVICE_ASKS_ANSWER : DMR_SERVICE_ASKS_NOTHING;

        case DMR_SIGNAL_CALL_ALERT:
            return toUs ? DMR_SERVICE_ASKS_ALERT : DMR_SERVICE_ASKS_NOTHING;

        case DMR_SIGNAL_EMERGENCY_ALARM:
            return hearsAlarm(sig, filter) ? DMR_SERVICE_ASKS_ALARM :
                                             DMR_SERVICE_ASKS_NOTHING;

        default:
            return DMR_SERVICE_ASKS_NOTHING;
    }
}

void dmrService_buildAnswer(const struct dmrSignal *request,
                            const uint32_t ownId, uint8_t *block)
{
    struct dmrSignal answer = {
        .dstId = request->srcId,
        .srcId = ownId,
        .kind = DMR_SIGNAL_CALL_ALERT_ACK,
        .fid = request->fid,
    };

    if (request->kind == DMR_SIGNAL_RADIO_CHECK)
        answer.kind = DMR_SIGNAL_RADIO_CHECK_ACK;

    struct dmrCsbk csbk;
    dmrCsbk_buildSignal(&csbk, &answer);
    dmrCsbk_build(&csbk, block);
}

void dmrServiceRequest_start(struct dmrServiceRequest *req,
                             const enum dmrService service,
                             const uint32_t dstId, const bool groupTarget,
                             const uint32_t ownId, const long long now)
{
    memset(req, 0, sizeof(*req));
    req->next = now;
    req->dstId = dstId;
    req->ownId = ownId;
    req->service = service;
    req->result = DMR_SERVICE_RUNNING;
    req->groupTarget = (service == DMR_SERVICE_EMERGENCY_ALARM) && groupTarget;
}

bool dmrServiceRequest_due(struct dmrServiceRequest *req, const long long now)
{
    if ((req->result != DMR_SERVICE_RUNNING) || (now < req->next))
        return false;

    bool alarm = (req->service == DMR_SERVICE_EMERGENCY_ALARM);
    uint8_t tries = alarm ? DMR_ALARM_TRIES : DMR_SERVICE_TRIES;
    if (req->tries < tries)
        return true;

    req->result = alarm ? DMR_SERVICE_SENT : DMR_SERVICE_NO_ANSWER;
    return false;
}

void dmrServiceRequest_build(const struct dmrServiceRequest *req,
                             uint8_t *block)
{
    struct dmrSignal sig = {
        .dstId = req->dstId,
        .srcId = req->ownId,
        .kind = DMR_SIGNAL_RADIO_CHECK,
        .fid = DMR_FID_MOTOROLA,
        .groupTarget = req->groupTarget,
    };

    if (req->service == DMR_SERVICE_CALL_ALERT)
        sig.kind = DMR_SIGNAL_CALL_ALERT;
    else if (req->service == DMR_SERVICE_EMERGENCY_ALARM)
        sig.kind = DMR_SIGNAL_EMERGENCY_ALARM;

    struct dmrCsbk csbk;
    dmrCsbk_buildSignal(&csbk, &sig);
    dmrCsbk_build(&csbk, block);
}

void dmrServiceRequest_sent(struct dmrServiceRequest *req, const long long now)
{
    req->tries++;

    if (req->service == DMR_SERVICE_EMERGENCY_ALARM)
        req->next = now + DMR_ALARM_GAP;
    else
        req->next = now + DMR_SERVICE_ANSWER_WAIT;
}

void dmrServiceRequest_fail(struct dmrServiceRequest *req, const int error)
{
    if (error == -EHOSTUNREACH)
        req->result = DMR_SERVICE_NO_REPEATER;
    else
        req->result = DMR_SERVICE_NOT_SENT;
}

/**
 * Get the opcode a request's CSBK goes with, as a NACK_Rsp names it.
 */
static uint8_t requestOpcode(const enum dmrService service)
{
    if (service == DMR_SERVICE_CALL_ALERT)
        return DMR_CSBKO_CALL_ALERT;

    return DMR_CSBKO_EXT_FUNCTION;
}

/**
 * Tell whether a signalling PDU acknowledges a request.
 */
static bool acknowledges(const struct dmrServiceRequest *req,
                         const struct dmrSignal *sig)
{
    switch (req->service) {
        case DMR_SERVICE_RADIO_CHECK:
            return sig->kind == DMR_SIGNAL_RADIO_CHECK_ACK;

        case DMR_SERVICE_CALL_ALERT:
            return sig->kind == DMR_SIGNAL_CALL_ALERT_ACK;

        default:
            return false;
    }
}

bool dmrServiceRequest_take(struct dmrServiceRequest *req,
                            const struct dmrCsbk *csbk)
{
    bool waits = (req->result == DMR_SERVICE_RUNNING) && (req->tries > 0)
              && (req->service != DMR_SERVICE_EMERGENCY_ALARM);
    if (waits == false)
        return false;

    struct dmrNackRsp nack;
    if (dmrCsbk_parseNackRsp(csbk, &nack) == 0) {
        bool refusal = (nack.dstId == req->ownId) && (nack.srcId == req->dstId)
                    && (nack.serviceType == requestOpcode(req->service));
        if (refusal)
            req->result = DMR_SERVICE_REFUSED;
        return refusal;
    }

    struct dmrSignal sig;
    if (dmrCsbk_parseSignal(csbk, &sig) != 0)
        return false;

    bool answer = acknowledges(req, &sig) && (sig.dstId == req->ownId)
               && (sig.srcId == req->dstId);
    if (answer)
        req->result = DMR_SERVICE_ANSWERED;
    return answer;
}
