/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/CsbkControl.h"
#include <string.h>

/*
 * Copies of a CSBK sent in a row come a burst apart, 60 ms, or a few bursts
 * apart when some are lost. One coming within this long of the last copy,
 * in milliseconds, is a repeat. A request sent again after its answer wait,
 * T_AckWait, 360 ms recommended in ETSI TS 102 361-2 annex A (page 85), is
 * a new one.
 */
#define DMR_CSBK_REPEAT_GAP 240

void dmrCsbkRx_reset(struct dmrCsbkRx *rx)
{
    memset(rx, 0, sizeof(*rx));
}

/**
 * Tell whether a block is a copy of the last CSBK taken, still coming, and
 * note it as the last one taken either way.
 */
static bool isRepeat(struct dmrCsbkRx *rx, const uint8_t *block,
                     const long long now)
{
    bool same = rx->seen && (memcmp(rx->last, block, DMR_CSBK_LENGTH) == 0);
    bool repeat = same && ((now - rx->lastTick) <= DMR_CSBK_REPEAT_GAP);

    memcpy(rx->last, block, DMR_CSBK_LENGTH);
    rx->lastTick = now;
    rx->seen = true;

    return repeat;
}

/**
 * Tell whether a standard CSBK opcode asks no service of the radio it is
 * addressed to: an answer, a preamble announcing what follows, the TDMA
 * direct mode timing, or the activation of a repeater, which is the
 * repeater's business. Every other standard opcode, known here or not, asks
 * for a service.
 */
static bool asksNoService(const uint8_t opcode)
{
    switch (opcode) {
        case DMR_CSBKO_UU_ANS_RSP:
        case DMR_CSBKO_CT_CSBK:
        case DMR_CSBKO_NACK_RSP:
        case DMR_CSBKO_BS_DWN_ACT:
        case DMR_CSBKO_PRE_CSBK:
            return true;

        default:
            return false;
    }
}

enum dmrCsbkRoute dmrCsbkRx_take(struct dmrCsbkRx *rx,
                                 const struct dmrBurst *burst,
                                 const uint32_t ownId, const long long now,
                                 struct dmrCsbk *csbk)
{
    bool isCsbk = (burst->kind == DMR_BURST_DATA)
               && (burst->dataType == DMR_DATA_CSBK)
               && (burst->length >= DMR_CSBK_LENGTH);
    if ((isCsbk == false) || (burst->crcOk == false))
        return DMR_CSBK_DROP;

    if (isRepeat(rx, burst->data, now))
        return DMR_CSBK_DROP;

    dmrCsbk_parse(burst->data, csbk);

    struct dmrSignal sig;
    if (dmrCsbk_parseSignal(csbk, &sig) == 0)
        return DMR_CSBK_SERVICE;

    if (csbk->fid != DMR_FID_STANDARD)
        return DMR_CSBK_VENDOR;

    bool forUs = (ownId != 0) && (dmrCsbk_target(csbk) == ownId);
    if ((forUs == false) || asksNoService(csbk->opcode))
        return DMR_CSBK_OTHER;

    return DMR_CSBK_UNSUPPORTED;
}

void dmrCsbkRx_buildFns(const struct dmrCsbk *request, const uint32_t ownId,
                        uint8_t *block)
{
    struct dmrNackRsp nack = {
        .dstId = dmrCsbk_source(request),
        .srcId = ownId,
        .serviceType = request->opcode,
        .reason = DMR_REASON_NOT_SUPPORTED,
        .msSourced = true,
    };

    struct dmrCsbk csbk;
    dmrCsbk_buildNackRsp(&csbk, &nack);
    dmrCsbk_build(&csbk, block);
}
