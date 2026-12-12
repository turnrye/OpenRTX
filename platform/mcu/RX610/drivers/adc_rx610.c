/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * RX610 A/D: four units of four inputs, ANn = unit n/4 channel n%4. Single
 * mode, started and polled as the stock firmware does (ADCSR = 0xA0 | ch).
 */
#include "adc_rx610.h"
#include "interfaces/arch_registers.h"

#define AD_BASE(u)      (0x00088040u + 0x20u * (u))
#define AD_ADDR(u, ch)  REG16(AD_BASE(u) + 2u * (ch))
#define AD_ADCSR(u)     REG8(AD_BASE(u) + 0x10u)
#define AD_ADCR(u)      REG8(AD_BASE(u) + 0x11u)
#define ADCSR_ADST      0x20u

uint16_t adc_rx610_read(unsigned int an)
{
    unsigned int unit = (an / 4u) & 3u;
    unsigned int ch   = an & 3u;

    SYSTEM_MSTPCRA &= ~MSTPCRA_AD(unit);
    AD_ADCR(unit)  = 0;             /* single mode, software trigger */
    AD_ADCSR(unit) = (uint8_t) (0xA0u | ch);
    for(uint32_t i = 0; i < 100000u && (AD_ADCSR(unit) & ADCSR_ADST); i++) ;

    return AD_ADDR(unit, ch) & 0x3FFu;
}
