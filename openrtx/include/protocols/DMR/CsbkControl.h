/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_CSBKCONTROL_H
#define DMR_CSBKCONTROL_H

#include "protocols/DMR/Burst.h"
#include "protocols/DMR/Csbk.h"
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Receiving control signalling blocks, CSBKs, from the bursts a baseband hands
 * over, and telling what each asks of the radio. A CSBK is mostly sent two or
 * three times in a row, and its first copy can come before the baseband locks
 * to the transmission: every copy that passed the baseband's check is taken,
 * and the repeats are left out.
 *
 * The signalling services of CsbkService.h, the radio check, the call alert
 * and the emergency alarm, and their answers, are handed on whoever they are
 * for, under either feature set they come in. Any other service of the
 * standard feature set asked of the radio individually is answered with
 * Feature Not Supported, ETSI TS 102 361-2 clause 5.1.2 (page 28), the one
 * service every radio has to support (clause 4.3, page 17). A unit to unit voice request,
 * the presence check of an individual call set up off air, is one such: the
 * radio receives individual calls set up by their voice header, but does not
 * take part in the off air call set up, and clause 5.2.2.1 (page 43) lets the
 * target refuse it with a NACK_Rsp.
 */

/**
 * What a received burst asks of the radio, as a CSBK.
 */
enum dmrCsbkRoute {
    DMR_CSBK_DROP,        ///< Not a CSBK, failed its check, or a repeat.
    DMR_CSBK_VENDOR,      ///< A manufacturer's feature set: left alone.
    DMR_CSBK_OTHER,       ///< Standard, asking nothing of this radio.
    DMR_CSBK_UNSUPPORTED, ///< A service asked of this radio, which it does
                          ///< not support: Feature Not Supported is owed.
    DMR_CSBK_SERVICE,     ///< A signalling service PDU, for anyone.
};

/**
 * State of the CSBK reception: the last CSBK taken, to leave its repeats out.
 */
struct dmrCsbkRx {
    long long lastTick;            ///< When a copy of it last came, ms.
    uint8_t last[DMR_CSBK_LENGTH]; ///< The last CSBK taken.
    bool seen;                     ///< A CSBK was taken.
};

/**
 * Start receiving CSBKs afresh.
 *
 * @param rx: CSBK reception state.
 */
void dmrCsbkRx_reset(struct dmrCsbkRx *rx);

/**
 * Take a received burst, and tell what it asks of the radio as a CSBK. Bursts
 * that came before the baseband locked to a transmission are taken; those
 * that failed its check are not. A copy of the last CSBK taken, coming while
 * its copies keep coming, is a repeat.
 *
 * @param rx: CSBK reception state.
 * @param burst: the burst.
 * @param ownId: the radio's DMR ID, 0 if it has none.
 * @param now: current time, ms.
 * @param csbk: destination for the CSBK, set unless DMR_CSBK_DROP.
 * @return what the CSBK asks of the radio.
 */
enum dmrCsbkRoute dmrCsbkRx_take(struct dmrCsbkRx *rx,
                                 const struct dmrBurst *burst,
                                 const uint32_t ownId, const long long now,
                                 struct dmrCsbk *csbk);

/**
 * Build the Feature Not Supported answer to a CSBK: a NACK_Rsp from this
 * radio to the station that asked, naming the service refused.
 *
 * @param request: the CSBK refused.
 * @param ownId: the radio's DMR ID.
 * @param block: destination, DMR_CSBK_LENGTH octets.
 */
void dmrCsbkRx_buildFns(const struct dmrCsbk *request, const uint32_t ownId,
                        uint8_t *block);

#ifdef __cplusplus
}
#endif

#endif /* DMR_CSBKCONTROL_H */
