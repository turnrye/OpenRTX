/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Csbk.h"
#include <errno.h>
#include <string.h>

/*
 * Octet 0 of a CSBK, ETSI TS 102 361-1 clause 9.1.8, figure 7.8 (page 67):
 * the last block flag, the protect flag and the opcode.
 */
#define DMR_CSBK_LB 0x80
#define DMR_CSBK_PF 0x40
#define DMR_CSBK_OPCODE_MASK 0x3F

/*
 * Where the two addresses sit in the opcode's octets, data[] counting from
 * octet 2: octets 4 to 6 and 7 to 9 of the CSBK.
 */
#define DMR_CSBK_ADDR_A 2
#define DMR_CSBK_ADDR_B 5

/*
 * NACK_Rsp octet 2, ETSI TS 102 361-2 table 7.6 (page 76): the additional
 * information field flag, the source type and the 6-bit service type.
 */
#define DMR_NACK_AIF 0x80
#define DMR_NACK_MS_SOURCED 0x40
#define DMR_NACK_SERVICE_MASK 0x3F

/*
 * Pre_CSBK octet 2, ETSI TS 102 361-2 table 7.7 (page 76): the data or CSBK
 * flag and the group or individual flag.
 */
#define DMR_PRE_DATA 0x80
#define DMR_PRE_GROUP 0x40

/*
 * Extended function octet 3, RadioFoundry's dmr-data.md section 4: the
 * function, its top bit set in the answer. The radio check is function 0;
 * the others, such as stun and revive, are left alone.
 */
#define DMR_EXT_ANSWER 0x80
#define DMR_EXT_FUNCTION_MASK 0x7F
#define DMR_EXT_RADIO_CHECK 0x00

/*
 * Emergency alarm octet 2, RadioFoundry's dmr-emergency.md section 2: set
 * when the target is a radio, clear for a group.
 */
#define DMR_ALARM_INDIVIDUAL 0x80

static uint32_t readAddress(const uint8_t *octets)
{
    return ((uint32_t)octets[0] << 16) | ((uint32_t)octets[1] << 8) | octets[2];
}

static void writeAddress(uint8_t *octets, const uint32_t address)
{
    octets[0] = (address >> 16) & 0xFF;
    octets[1] = (address >> 8) & 0xFF;
    octets[2] = address & 0xFF;
}

/**
 * Tell whether a CSBK is the standard feature set's PDU of an opcode.
 */
static bool isStandard(const struct dmrCsbk *csbk, const enum dmrCsbko opcode)
{
    return (csbk->fid == DMR_FID_STANDARD) && (csbk->opcode == opcode);
}

/**
 * Start a standard CSBK of an opcode: the last block, unprotected, every
 * octet the opcode defines cleared, and its two addresses, the first in
 * octets 4 to 6.
 */
static void startStandard(struct dmrCsbk *csbk, const uint8_t opcode,
                          const uint32_t first, const uint32_t second)
{
    memset(csbk, 0, sizeof(*csbk));
    csbk->lastBlock = true;
    csbk->opcode = opcode;
    csbk->fid = DMR_FID_STANDARD;
    writeAddress(&csbk->data[DMR_CSBK_ADDR_A], first);
    writeAddress(&csbk->data[DMR_CSBK_ADDR_B], second);
}

void dmrCsbk_parse(const uint8_t *block, struct dmrCsbk *csbk)
{
    csbk->lastBlock = (block[0] & DMR_CSBK_LB) != 0;
    csbk->protect = (block[0] & DMR_CSBK_PF) != 0;
    csbk->opcode = block[0] & DMR_CSBK_OPCODE_MASK;
    csbk->fid = block[1];
    memcpy(csbk->data, &block[2], DMR_CSBK_DATA_LENGTH);
}

void dmrCsbk_build(const struct dmrCsbk *csbk, uint8_t *block)
{
    block[0] = csbk->opcode & DMR_CSBK_OPCODE_MASK;
    if (csbk->lastBlock)
        block[0] |= DMR_CSBK_LB;
    if (csbk->protect)
        block[0] |= DMR_CSBK_PF;

    block[1] = csbk->fid;
    memcpy(&block[2], csbk->data, DMR_CSBK_DATA_LENGTH);
}

/*
 * NACK_Rsp is the one standard PDU giving the source address first: table 7.6
 * makes it the additional information field.
 */
uint32_t dmrCsbk_target(const struct dmrCsbk *csbk)
{
    if (isStandard(csbk, DMR_CSBKO_NACK_RSP))
        return readAddress(&csbk->data[DMR_CSBK_ADDR_B]);

    return readAddress(&csbk->data[DMR_CSBK_ADDR_A]);
}

uint32_t dmrCsbk_source(const struct dmrCsbk *csbk)
{
    if (isStandard(csbk, DMR_CSBKO_NACK_RSP))
        return readAddress(&csbk->data[DMR_CSBK_ADDR_A]);

    return readAddress(&csbk->data[DMR_CSBK_ADDR_B]);
}

int dmrCsbk_parseBsDwnAct(const struct dmrCsbk *csbk, struct dmrBsDwnAct *act)
{
    if (isStandard(csbk, DMR_CSBKO_BS_DWN_ACT) == false)
        return -EINVAL;

    act->bsId = dmrCsbk_target(csbk);
    act->srcId = dmrCsbk_source(csbk);
    return 0;
}

void dmrCsbk_buildBsDwnAct(struct dmrCsbk *csbk, const struct dmrBsDwnAct *act)
{
    startStandard(csbk, DMR_CSBKO_BS_DWN_ACT, act->bsId, act->srcId);
}

/*
 * UU_V_Req and UU_Ans_Rsp, tables 7.5b and 7.5c: octet 2 holds the service
 * options, octet 3 is reserved in the request and holds the answer in the
 * response.
 */
static void parseUuVoice(const struct dmrCsbk *csbk, struct dmrUuVoice *uu)
{
    uu->dstId = dmrCsbk_target(csbk);
    uu->srcId = dmrCsbk_source(csbk);
    uu->serviceOptions = csbk->data[0];
    uu->answer = csbk->data[1];
}

int dmrCsbk_parseUuVReq(const struct dmrCsbk *csbk, struct dmrUuVoice *req)
{
    if (isStandard(csbk, DMR_CSBKO_UU_V_REQ) == false)
        return -EINVAL;

    parseUuVoice(csbk, req);
    req->answer = 0;
    return 0;
}

void dmrCsbk_buildUuVReq(struct dmrCsbk *csbk, const struct dmrUuVoice *req)
{
    startStandard(csbk, DMR_CSBKO_UU_V_REQ, req->dstId, req->srcId);
    csbk->data[0] = req->serviceOptions;
}

int dmrCsbk_parseUuAnsRsp(const struct dmrCsbk *csbk, struct dmrUuVoice *rsp)
{
    if (isStandard(csbk, DMR_CSBKO_UU_ANS_RSP) == false)
        return -EINVAL;

    parseUuVoice(csbk, rsp);
    return 0;
}

void dmrCsbk_buildUuAnsRsp(struct dmrCsbk *csbk, const struct dmrUuVoice *rsp)
{
    startStandard(csbk, DMR_CSBKO_UU_ANS_RSP, rsp->dstId, rsp->srcId);
    csbk->data[0] = rsp->serviceOptions;
    csbk->data[1] = rsp->answer;
}

int dmrCsbk_parseNackRsp(const struct dmrCsbk *csbk, struct dmrNackRsp *nack)
{
    if (isStandard(csbk, DMR_CSBKO_NACK_RSP) == false)
        return -EINVAL;

    nack->dstId = dmrCsbk_target(csbk);
    nack->srcId = dmrCsbk_source(csbk);
    nack->serviceType = csbk->data[0] & DMR_NACK_SERVICE_MASK;
    nack->msSourced = (csbk->data[0] & DMR_NACK_MS_SOURCED) != 0;
    nack->reason = csbk->data[1];
    return 0;
}

void dmrCsbk_buildNackRsp(struct dmrCsbk *csbk, const struct dmrNackRsp *nack)
{
    startStandard(csbk, DMR_CSBKO_NACK_RSP, nack->srcId, nack->dstId);

    csbk->data[0] = DMR_NACK_AIF | (nack->serviceType & DMR_NACK_SERVICE_MASK);
    if (nack->msSourced)
        csbk->data[0] |= DMR_NACK_MS_SOURCED;

    csbk->data[1] = nack->reason;
}

int dmrCsbk_parsePreCsbk(const struct dmrCsbk *csbk, struct dmrPreCsbk *pre)
{
    if (isStandard(csbk, DMR_CSBKO_PRE_CSBK) == false)
        return -EINVAL;

    pre->dstId = dmrCsbk_target(csbk);
    pre->srcId = dmrCsbk_source(csbk);
    pre->dataFollows = (csbk->data[0] & DMR_PRE_DATA) != 0;
    pre->groupTarget = (csbk->data[0] & DMR_PRE_GROUP) != 0;
    pre->blocksToFollow = csbk->data[1];
    return 0;
}

void dmrCsbk_buildPreCsbk(struct dmrCsbk *csbk, const struct dmrPreCsbk *pre)
{
    startStandard(csbk, DMR_CSBKO_PRE_CSBK, pre->dstId, pre->srcId);

    if (pre->dataFollows)
        csbk->data[0] |= DMR_PRE_DATA;
    if (pre->groupTarget)
        csbk->data[0] |= DMR_PRE_GROUP;

    csbk->data[1] = pre->blocksToFollow;
}

/**
 * Tell whether a CSBK is under a feature set the signalling services come in.
 */
static bool isSignalFid(const uint8_t fid)
{
    return (fid == DMR_FID_STANDARD) || (fid == DMR_FID_MOTOROLA);
}

/*
 * The radio check, request and answer alike, carries the checking radio in
 * octets 4 to 6 and the checked one in octets 7 to 9. Every other signalling
 * PDU carries its target first.
 */
static int parseRadioCheck(const struct dmrCsbk *csbk, struct dmrSignal *sig)
{
    if ((csbk->data[1] & DMR_EXT_FUNCTION_MASK) != DMR_EXT_RADIO_CHECK)
        return -ENOTSUP;

    uint32_t checker = readAddress(&csbk->data[DMR_CSBK_ADDR_A]);
    uint32_t checked = readAddress(&csbk->data[DMR_CSBK_ADDR_B]);

    if (csbk->data[1] & DMR_EXT_ANSWER) {
        sig->kind = DMR_SIGNAL_RADIO_CHECK_ACK;
        sig->dstId = checker;
        sig->srcId = checked;
    } else {
        sig->kind = DMR_SIGNAL_RADIO_CHECK;
        sig->dstId = checked;
        sig->srcId = checker;
    }

    return 0;
}

int dmrCsbk_parseSignal(const struct dmrCsbk *csbk, struct dmrSignal *sig)
{
    if (isSignalFid(csbk->fid) == false)
        return -EINVAL;

    struct dmrSignal out = {
        .dstId = readAddress(&csbk->data[DMR_CSBK_ADDR_A]),
        .srcId = readAddress(&csbk->data[DMR_CSBK_ADDR_B]),
        .fid = csbk->fid,
    };

    switch (csbk->opcode) {
        case DMR_CSBKO_CALL_ALERT:
            out.kind = DMR_SIGNAL_CALL_ALERT;
            break;

        case DMR_CSBKO_CALL_ALERT_ACK:
            out.kind = DMR_SIGNAL_CALL_ALERT_ACK;
            break;

        case DMR_CSBKO_EXT_FUNCTION: {
            int ret = parseRadioCheck(csbk, &out);
            if (ret < 0)
                return ret;
            break;
        }

        case DMR_CSBKO_EMERGENCY_ALARM:
            out.kind = DMR_SIGNAL_EMERGENCY_ALARM;
            out.groupTarget = (csbk->data[0] & DMR_ALARM_INDIVIDUAL) == 0;
            break;

        default:
            return -EINVAL;
    }

    *sig = out;
    return 0;
}

void dmrCsbk_buildSignal(struct dmrCsbk *csbk, const struct dmrSignal *sig)
{
    switch (sig->kind) {
        case DMR_SIGNAL_CALL_ALERT:
            startStandard(csbk, DMR_CSBKO_CALL_ALERT, sig->dstId, sig->srcId);
            break;

        case DMR_SIGNAL_CALL_ALERT_ACK:
            startStandard(csbk, DMR_CSBKO_CALL_ALERT_ACK, sig->dstId,
                          sig->srcId);
            break;

        case DMR_SIGNAL_RADIO_CHECK:
            startStandard(csbk, DMR_CSBKO_EXT_FUNCTION, sig->srcId, sig->dstId);
            csbk->data[1] = DMR_EXT_RADIO_CHECK;
            break;

        case DMR_SIGNAL_RADIO_CHECK_ACK:
            startStandard(csbk, DMR_CSBKO_EXT_FUNCTION, sig->dstId, sig->srcId);
            csbk->data[1] = DMR_EXT_ANSWER | DMR_EXT_RADIO_CHECK;
            break;

        case DMR_SIGNAL_EMERGENCY_ALARM:
            startStandard(csbk, DMR_CSBKO_EMERGENCY_ALARM, sig->dstId,
                          sig->srcId);
            if (sig->groupTarget == false)
                csbk->data[0] = DMR_ALARM_INDIVIDUAL;
            break;
    }

    csbk->fid = sig->fid;
}
