/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DQPSK_CAL_AK2365A_H
#define DQPSK_CAL_AK2365A_H

#include "calibration/calibInfo_DQPSK.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * pi/4-DQPSK calibration of the AK2365A receive path of a CS7000-PLUS, with
 * the widest IF filter and the detector's wide output level, measured on the
 * radio: dqpsk_cal_AK2365A.c.
 */
extern const struct dqpskCalibration dqpskCal_AK2365A;

/**
 * The same, made from a model of that receive path, for the Linux emulator
 * and the host tests: dqpsk_cal_AK2365A_model.c.
 */
extern const struct dqpskCalibration dqpskCal_AK2365A_model;

#ifdef __cplusplus
}
#endif

#endif // DQPSK_CAL_AK2365A_H
