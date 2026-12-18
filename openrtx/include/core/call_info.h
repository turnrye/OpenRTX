/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CALL_INFO_H
#define CALL_INFO_H

#include "rtx/rtx.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The call a receiver hears, or heard last: what the rtx status says of it,
 * the same for every operating mode. Lists of stations heard keep it, and a
 * radio made of several processors carries it from the radio to its UIs.
 */
struct callInfo {
    uint32_t srcId;        ///< DMR or P25 source
    uint32_t dstId;        ///< DMR or P25 destination
    uint16_t code;         ///< DMR colour code or P25 NAC
    uint8_t mode;          ///< Operating mode it is heard in, OPMODE_NONE: none
    uint8_t receiver;      ///< Receiver it is heard on
    uint8_t algId;         ///< P25 encryption algorithm
    uint8_t active    : 1; ///< Being received now
    uint8_t group     : 1; ///< To a talkgroup, not to one station
    uint8_t encrypted : 1; ///< Encrypted
    uint8_t emergency : 1; ///< An emergency call
    uint8_t           : 4;
    char src[11];          ///< M17 source, D-STAR MY
    char suffix[5];        ///< D-STAR MY suffix
    char dst[11];          ///< M17 destination, D-STAR UR
    char rpt1[11];         ///< D-STAR RPT1, M17 traffic originator
    char rpt2[11];         ///< D-STAR RPT2, M17 reflector module
    char text[56];         ///< Talker alias, slow data text or meta text
};

/**
 * Describe the call an rtx status receives.
 *
 * @param status: rtx status of a receiver.
 * @param receiver: which receiver it is.
 * @param info: filled with the call, OPMODE_NONE as its mode for none.
 */
void callInfo_fromStatus(const rtxStatus_t *status, uint8_t receiver,
                         struct callInfo *info);

/**
 * Write a call into the fields of an rtx status that receive it, clearing
 * those of the other modes.
 *
 * @param info: call.
 * @param status: rtx status.
 */
void callInfo_toStatus(const struct callInfo *info, rtxStatus_t *status);

#ifdef __cplusplus
}
#endif

#endif /* CALL_INFO_H */
