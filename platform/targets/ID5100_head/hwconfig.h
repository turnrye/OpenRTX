/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef HWCONFIG_H
#define HWCONFIG_H

#include "pinmap.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Icom ID-5100 CONTROLLER HEAD target (WIP).
 *
 * MCU:     ST STM32F101VF (Cortex-M3, no FPU).
 * Display: 320x128 8-bit 8080-bus grayscale STN over the STM32 FSMC, driven by
 *          the validated id5100_lcd core (platform/drivers/display).
 * Links:   USART3 -> MAIN unit (body), USART2 -> GPS.
 *
 * This header intentionally does NOT include an "stm32f1xx.h" CMSIS device
 * header: no STM32F1xx MCU support exists in-tree yet (the body/MAIN targets
 * are STM32F4xx). Keeping the display path header-light lets the display module
 * compile for the F101 ahead of the full MCU/miosix board bring-up. See
 * README.md in this directory for what remains.
 */

/* ---- LCD FSMC window (bank1 NE1, 8-bit) --------------------------------- *
 * RS (LCDCD) is wired to FSMC address line A16: A16=0 -> command, A16=1 ->
 * data. Reset is PA7 (active low). Addresses are from the RE
 * (icom-id5100: analysis/firmware-maps/stm32-lcd-init.md).
 */
#define LCD_FSMC_BASE      0x60000000u
#define LCD_FSMC_CMD_ADDR  0x6000FFFFu   /* A16 = 0 */
#define LCD_FSMC_DATA_ADDR 0x60010000u   /* A16 = 1 (RS high) */

/* Screen dimensions */
#define CONFIG_SCREEN_WIDTH  320
#define CONFIG_SCREEN_HEIGHT 128

/* Screen pixel format: 1bpp monochrome */
#define CONFIG_PIX_FMT_BW

/* Screen has adjustable contrast (panel cmd 0x81) */
#define CONFIG_SCREEN_CONTRAST
#define CONFIG_DEFAULT_CONTRAST 0x87     /* stock init value (id5100_lcd INIT) */

/*
 * Backlight: pin not yet mapped -> display_setBacklightLevel() is a stub for
 * now, so CONFIG_SCREEN_BRIGHTNESS is intentionally left undefined (TBD).
 */

/* Battery: head is bus-powered from the body, no battery gauge. */
#define CONFIG_BAT_NONE

#ifdef __cplusplus
}
#endif

#endif /* HWCONFIG_H */
