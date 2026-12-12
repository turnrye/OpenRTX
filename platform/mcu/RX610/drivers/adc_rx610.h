/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * RX610 10-bit A/D, single conversions (HW manual section 23).
 */
#ifndef ADC_RX610_H
#define ADC_RX610_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Convert one channel.
 *
 * @param an: analog input, AN0..AN15.
 * @return 10-bit result.
 */
uint16_t adc_rx610_read(unsigned int an);

#ifdef __cplusplus
}
#endif

#endif /* ADC_RX610_H */
