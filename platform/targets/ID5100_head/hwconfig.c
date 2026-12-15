/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <drivers/ADC/adc_stm32.h>
#include <hwconfig.h>
#include <pthread.h>

static pthread_mutex_t adcMutex;

/* 12-bit ADC, 3.3V reference: 806uV/LSB */
ADC_STM32_DEVICE_DEFINE(adc1, ADC1, &adcMutex, 806)
