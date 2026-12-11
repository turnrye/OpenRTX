/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DQPSK_CAL_BK4819_H
#define DQPSK_CAL_BK4819_H

#include "calibration/calibInfo_DQPSK.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * pi/4-DQPSK calibration of the BK4819 in the wide receive path of the
 * Retevis C62: dqpsk_cal_BK4819.c. NOT MEASURED yet: until a C62 is, it is
 * the model's.
 */
extern const struct dqpskCalibration dqpskCal_BK4819;

/**
 * The same, made from a model of that receive path, for the host tests:
 * dqpsk_cal_BK4819_model.c.
 */
extern const struct dqpskCalibration dqpskCal_BK4819_model;

/*
 * The tables of the model, which dqpskCal_BK4819 uses until a C62 is
 * measured.
 */
extern const int16_t dqpskBK4819ModelCentre[DQPSK_TABLE_SIZE];
extern const int16_t dqpskBK4819ModelBelow[DQPSK_TABLE_SIZE];
extern const int16_t dqpskBK4819ModelAbove[DQPSK_TABLE_SIZE];

#ifdef __cplusplus
}
#endif

#endif // DQPSK_CAL_BK4819_H
