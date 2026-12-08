/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ANDROID_HOST_H
#define ANDROID_HOST_H

#include <stdint.h>

/**
 * Thread-safe function returning the charge of the phone's battery, as
 * OpenRTXActivity last reported it.
 *
 * @return the charge in percent, 100 until the first report.
 */
uint8_t androidHost_getBatteryCharge(void);

#endif /* ANDROID_HOST_H */
