/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/call_info.h"
#include <string.h>

/**
 * Copy a text into a fixed array, terminated and padded with zeros.
 *
 * @param dst: destination.
 * @param size: its size.
 * @param src: text, terminated or filling srcSize.
 * @param srcSize: size of the source array.
 */
static void copyText(char *dst, const size_t size, const char *src,
                     const size_t srcSize)
{
    size_t n = strnlen(src, srcSize);

    if (n > (size - 1))
        n = size - 1;
    memset(dst, 0, size);
    memcpy(dst, src, n);
}

/// Copy a text field between a call and an rtx status
#define COPY_TEXT(dst, src) copyText(dst, sizeof(dst), src, sizeof(src))

void callInfo_fromStatus(const rtxStatus_t *status, uint8_t receiver,
                         struct callInfo *info)
{
    const rtxStatus_t *st = status;
    struct callInfo *c = info;

    memset(c, 0, sizeof(*c));
    c->receiver = receiver;

    switch (st->opMode) {
        case OPMODE_M17:
            if (st->M17_src[0] == '\0')
                return;
            c->active = st->lsfOk;
            COPY_TEXT(c->src, st->M17_src);
            COPY_TEXT(c->dst, st->M17_dst);
            COPY_TEXT(c->rpt1, st->M17_link);
            COPY_TEXT(c->rpt2, st->M17_refl);
            COPY_TEXT(c->text, st->M17_meta_text);
            break;

        case OPMODE_DMR:
            if (st->dmrRxSrcId == 0)
                return;
            c->active = st->dmrLcValid;
            c->srcId = st->dmrRxSrcId;
            c->dstId = st->dmrRxDstId;
            c->group = st->dmrRxGroupCall;
            c->code = st->dmrRxColorCode;
#ifdef CONFIG_DMR
            COPY_TEXT(c->text, st->dmrRxAlias);
#endif
            break;

        case OPMODE_P25:
            if (st->P25_SrcId == 0)
                return;
            c->active = st->lsfOk;
            c->srcId = st->P25_SrcId;
            c->dstId = st->P25_DstId;
            c->group = st->p25RxGroupCall;
            c->code = st->p25RxNac;
            c->encrypted = st->p25RxEncrypted;
            c->emergency = st->p25RxEmergency;
            c->algId = st->p25RxAlgId;
            break;

#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            if (st->dstarRxMy[0] == '\0')
                return;
            c->active = st->lsfOk;
            COPY_TEXT(c->src, st->dstarRxMy);
            COPY_TEXT(c->suffix, st->dstarRxSuffix);
            COPY_TEXT(c->dst, st->dstarRxUr);
            COPY_TEXT(c->rpt1, st->dstarRxRpt1);
            COPY_TEXT(c->rpt2, st->dstarRxRpt2);
            COPY_TEXT(c->text, st->dstarRxText);
            break;
#endif

        default:
            return;
    }

    c->mode = st->opMode;
}

void callInfo_toStatus(const struct callInfo *info, rtxStatus_t *status)
{
    const struct callInfo *c = info;
    rtxStatus_t *st = status;

    memset(st->M17_dst, 0, sizeof(st->M17_dst));
    memset(st->M17_src, 0, sizeof(st->M17_src));
    memset(st->M17_link, 0, sizeof(st->M17_link));
    memset(st->M17_refl, 0, sizeof(st->M17_refl));
    memset(st->M17_meta_text, 0, sizeof(st->M17_meta_text));
    st->dmrRxSrcId = 0;
    st->dmrRxDstId = 0;
    st->dmrRxColorCode = 0;
    st->dmrRxGroupCall = 0;
    st->dmrLcValid = 0;
    st->P25_SrcId = 0;
    st->P25_DstId = 0;
    st->p25RxNac = 0;
    st->p25RxEncrypted = 0;
    st->p25RxGroupCall = 0;
    st->p25RxEmergency = 0;
    st->p25RxAlgId = 0;
#ifdef CONFIG_DMR
    memset(st->dmrRxAlias, 0, sizeof(st->dmrRxAlias));
#endif
#ifdef CONFIG_DSTAR
    memset(st->dstarRxMy, 0, sizeof(st->dstarRxMy));
    memset(st->dstarRxSuffix, 0, sizeof(st->dstarRxSuffix));
    memset(st->dstarRxUr, 0, sizeof(st->dstarRxUr));
    memset(st->dstarRxRpt1, 0, sizeof(st->dstarRxRpt1));
    memset(st->dstarRxRpt2, 0, sizeof(st->dstarRxRpt2));
    memset(st->dstarRxText, 0, sizeof(st->dstarRxText));
#endif

    switch (c->mode) {
        case OPMODE_M17:
            COPY_TEXT(st->M17_src, c->src);
            COPY_TEXT(st->M17_dst, c->dst);
            COPY_TEXT(st->M17_link, c->rpt1);
            COPY_TEXT(st->M17_refl, c->rpt2);
            COPY_TEXT(st->M17_meta_text, c->text);
            break;

        case OPMODE_DMR:
            st->dmrRxSrcId = c->srcId;
            st->dmrRxDstId = c->dstId;
            st->dmrRxGroupCall = c->group;
            st->dmrRxColorCode = c->code & 0x0Fu;
            st->dmrLcValid = c->active;
#ifdef CONFIG_DMR
            COPY_TEXT(st->dmrRxAlias, c->text);
#endif
            break;

        case OPMODE_P25:
            st->P25_SrcId = c->srcId;
            st->P25_DstId = c->dstId;
            st->p25RxGroupCall = c->group;
            st->p25RxNac = c->code;
            st->p25RxEncrypted = c->encrypted;
            st->p25RxEmergency = c->emergency;
            st->p25RxAlgId = c->algId;
            break;

#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            COPY_TEXT(st->dstarRxMy, c->src);
            COPY_TEXT(st->dstarRxSuffix, c->suffix);
            COPY_TEXT(st->dstarRxUr, c->dst);
            COPY_TEXT(st->dstarRxRpt1, c->rpt1);
            COPY_TEXT(st->dstarRxRpt2, c->rpt2);
            COPY_TEXT(st->dstarRxText, c->text);
            break;
#endif

        default:
            break;
    }
}
