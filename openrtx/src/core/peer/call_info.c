/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/peer.h"
#include <string.h>

/** Copy a text, cut to the room of the destination and terminated. */
static void copyText(char *dst, size_t room, const char *src, size_t srcLen)
{
    size_t n = strnlen(src, srcLen);
    if (n > room - 1)
        n = room - 1;

    memcpy(dst, src, n);
    dst[n] = '\0';
}

#define COPY(dst, src) copyText((dst), sizeof(dst), (src), sizeof(src))

void peer_callFromStatus(const rtxStatus_t *status, bool active,
                         uint8_t receiver, struct peerCall *call)
{
    struct peerCall c;

    memset(&c, 0, sizeof(c));
    c.mode = status->opMode;
    c.receiver = receiver;
    if (active)
        c.flags |= PEER_CALL_ACTIVE;

    switch (status->opMode) {
        case OPMODE_M17:
            COPY(c.src, status->M17_src);
            COPY(c.dst, status->M17_dst);
            COPY(c.text, status->M17_meta_text);
            if (!status->lsfOk)
                c.flags &= (uint8_t)~PEER_CALL_ACTIVE;
            break;

        case OPMODE_DMR:
            c.srcId = status->dmrRxSrcId;
            c.dstId = status->dmrRxDstId;
            c.access = status->dmrRxColorCode;
            if (status->dmrRxGroupCall)
                c.flags |= PEER_CALL_GROUP;
#ifdef CONFIG_DMR
            COPY(c.src, status->dmrRxAlias);
#endif
            break;

        case OPMODE_P25:
            c.srcId = status->P25_SrcId;
            c.dstId = status->P25_DstId;
            c.access = status->p25RxNac;
            if (status->p25RxGroupCall)
                c.flags |= PEER_CALL_GROUP;
            if (status->p25RxEncrypted)
                c.flags |= PEER_CALL_ENCRYPTED;
            if (status->p25RxEmergency)
                c.flags |= PEER_CALL_EMERGENCY;
            break;

#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            COPY(c.src, status->dstarRxMy);
            COPY(c.srcExt, status->dstarRxSuffix);
            COPY(c.dst, status->dstarRxUr);
            COPY(c.rpt1, status->dstarRxRpt1);
            COPY(c.rpt2, status->dstarRxRpt2);
            COPY(c.text, status->dstarRxText);
            break;
#endif

        default:
            break;
    }

    /* A new call: another mode or caller, or a call starting again */
    const bool started = ((c.flags & PEER_CALL_ACTIVE) != 0)
                      && ((call->flags & PEER_CALL_ACTIVE) == 0);
    const bool other = (c.mode != call->mode) || (c.srcId != call->srcId)
                    || (c.receiver != call->receiver)
                    || (strcmp(c.src, call->src) != 0);
    c.seq = call->seq;
    if (started || ((c.flags & PEER_CALL_ACTIVE) && other))
        c.seq++;

    *call = c;
}

void peer_callToStatus(const struct peerCall *call, rtxStatus_t *status)
{
    const bool active = (call->flags & PEER_CALL_ACTIVE) != 0;

    status->rxReceiver = call->receiver;

    switch (call->mode) {
        case OPMODE_M17:
            COPY(status->M17_src, call->src);
            COPY(status->M17_dst, call->dst);
            COPY(status->M17_meta_text, call->text);
            break;

        case OPMODE_DMR:
            status->dmrRxSrcId = call->srcId;
            status->dmrRxDstId = call->dstId;
            status->dmrRxColorCode = call->access & 0x0F;
            status->dmrRxGroupCall = (call->flags & PEER_CALL_GROUP) != 0;
            status->dmrLcValid = active;
#ifdef CONFIG_DMR
            COPY(status->dmrRxAlias, call->src);
#endif
            break;

        case OPMODE_P25:
            status->P25_SrcId = call->srcId;
            status->P25_DstId = call->dstId;
            status->p25RxNac = call->access;
            status->p25RxGroupCall = (call->flags & PEER_CALL_GROUP) != 0;
            status->p25RxEncrypted = (call->flags & PEER_CALL_ENCRYPTED) != 0;
            status->p25RxEmergency = (call->flags & PEER_CALL_EMERGENCY) != 0;
            break;

#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            COPY(status->dstarRxMy, call->src);
            COPY(status->dstarRxSuffix, call->srcExt);
            COPY(status->dstarRxUr, call->dst);
            COPY(status->dstarRxRpt1, call->rpt1);
            COPY(status->dstarRxRpt2, call->rpt2);
            COPY(status->dstarRxText, call->text);
            break;
#endif

        default:
            break;
    }
}
