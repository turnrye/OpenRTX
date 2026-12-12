/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <hwconfig.h>
#include <peripherals/gpio.h>
#include <interfaces/display.h>
#include "backlight.h"

/*
 * ID-5100 head backlight. The LED driver dims from the analog DIM_DA line,
 * which the stock firmware drives from DAC channel 1 (PA4) with 8-bit values
 * written to DHR8R1: no trigger, no waveform, output buffer disabled. The
 * stock brightness steps come from the main unit over the link, so the useful
 * range of the 0-255 DAC code is not known yet; map 0-100% linearly.
 */

void backlight_init()
{
    gpio_setMode(LCD_BKLIGHT, ANALOG);

    RCC->APB1ENR |= RCC_APB1ENR_DACEN;
    __DSB();

    DAC->DHR8R1 = 0;
    DAC->CR = DAC_CR_BOFF1 | DAC_CR_EN1;
}

void backlight_terminate()
{
    DAC->DHR8R1 = 0;
    DAC->CR = 0;
    RCC->APB1ENR &= ~RCC_APB1ENR_DACEN;
}

/*
 * This function is defined in display.h
 */
void display_setBacklightLevel(uint8_t level)
{
    if (level > 100)
        level = 100;

    DAC->DHR8R1 = ((uint32_t)level * 255) / 100;
}
