/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef HWCONFIG_H
#define HWCONFIG_H

#include "stm32f1xx.h"
#include "pinmap.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Icom ID-5100 controller head.
 *
 * MCU:     ST STM32F101VFT6, Cortex-M3, 768KB flash, 80KB RAM, no FPU.
 * Clock:   9.8304MHz crystal (X1), PLL x2 -> 19.6608MHz, the stock setting.
 * Display: 320x128 1bpp STN on the FSMC (platform/drivers/display).
 * Links:   USART3 -> main unit, USART2 -> GPS.
 */

enum adcChannel {
    ADC_R_VOL_CH = 10, ///< Band B [VOL] potentiometer
    ADC_R_SQL_CH = 11, ///< Band B [SQL] potentiometer
    ADC_L_VOL_CH = 12, ///< Band A [VOL] potentiometer
    ADC_L_SQL_CH = 13, ///< Band A [SQL] potentiometer
    ADC_TEMP_CH = 14,  ///< LCD controller temperature sense
};

extern const struct Adc adc1;

/* ---- LCD FSMC window (bank1 NE1, 8-bit) --------------------------------- *
 * RS (LCDCD) is wired to FSMC address line A16: A16=0 -> command, A16=1 ->
 * data.
 */
#define LCD_FSMC_BASE 0x60000000u
#define LCD_FSMC_CMD_ADDR 0x6000FFFFu  /* A16 = 0 */
#define LCD_FSMC_DATA_ADDR 0x60010000u /* A16 = 1 (RS high) */

/* Screen dimensions */
#define CONFIG_SCREEN_WIDTH 320
#define CONFIG_SCREEN_HEIGHT 128

/* Screen pixel format: 1bpp monochrome */
#define CONFIG_PIX_FMT_BW

/* Screen has adjustable contrast (panel cmd 0x81) */
#define CONFIG_SCREEN_CONTRAST
#define CONFIG_DEFAULT_CONTRAST 0x87 /* stock init value (id5100_lcd INIT) */

/* Screen has adjustable brightness (DAC driven backlight) */
#define CONFIG_SCREEN_BRIGHTNESS

/* Resistive touch panel (touch_ID5100.c) */
#define CONFIG_TOUCH

/*
 * Touch panel raw 12-bit range, edge to edge of the screen.
 * TODO(id5100-head): placeholders, measure on the panel; the stock firmware
 * gets its calibration from the main unit.
 */
#define TOUCH_RAW_X_MIN 200
#define TOUCH_RAW_X_MAX 3900
#define TOUCH_RAW_Y_MIN 200
#define TOUCH_RAW_Y_MAX 3900

/* Real time clock, kept by the main unit and read over the link */
#define CONFIG_RTC

/* Battery: head is bus-powered from the body, no battery gauge. */
#define CONFIG_BAT_NONE

#ifdef __cplusplus
}
#endif

#endif /* HWCONFIG_H */
