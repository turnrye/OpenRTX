/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * pi/4-DQPSK receive calibration of the BK4819 in the wide receive path of
 * the Retevis C62, the one radio_rxCalibration() hands TETRA there.
 *
 * NOT MEASURED: until a C62 is measured on the bench (docs/tetra.md, "TETRA
 * on the C62"), this is the calibration of the model of that receive path,
 * dqpsk_cal_BK4819_model.c, whose tables it points to. The measured tables
 * and values replace them here, as for dqpsk_cal_AK2365A.c; nothing else
 * changes.
 */

#include "drivers/baseband/dqpsk_cal_BK4819.h"

const struct dqpskCalibration dqpskCal_BK4819 = {
    .table = dqpskBK4819ModelCentre,
    .below = dqpskBK4819ModelBelow,
    .above = dqpskBK4819ModelAbove,
    .hzPerLsbQ16 = 30676,
    .offsetStepHz = 500,
    .offsetGainQ8 = 256,
    .biasHz = 0,
    .burstTaps = { 1350, 4534, 2274, -821, 119, 34, },
    .frontDelay = 14,
};
