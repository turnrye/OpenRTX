/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The ID-5100 main unit's I2C devices on its bit-banged buses.
 */
#include <pthread.h>
#include "hwconfig.h"
#include "Id5100Bus.hpp"

using namespace id5100;

static BitI2c rtcBus(3, 5, 6); // RTC_SCL = P35, RTC_SDA = P36
static pthread_mutex_t rtcMutex = PTHREAD_MUTEX_INITIALIZER;

const struct i2cDevice rtc_i2c = { &bitI2cApi, &rtcBus, &rtcMutex };

void rtcI2c_init()
{
    i2c_acquire(&rtc_i2c);
    rtcBus.init();
    i2c_release(&rtc_i2c);
}
