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

/*
 * The two knob assemblies are concentric, one per side: the larger OUTER ring
 * is the [SQL] control and the smaller INNER knob is [VOL]. Left side is band
 * A (L_ nets), right side is band B (R_ nets). Ring assignments per the AA4TE
 * ID-5100A Programming Guide
 * (routersandrepeaters.net/docs/ID-5100A-Programming-Guide.pdf) and Icom's
 * Basic Manual panel description ("SQUELCH CONTROL [SQL]", "VOLUME CONTROL
 * [VOL]"); the pot sections carry the same [VOL]/[SQL] names as the nets
 * L/R_VOLV and L/R_SQLV (service manual port table, p.4-8).
 */
enum adcChannel {
    ADC_R_VOL_CH = 10, ///< Band B [VOL] pot, the right INNER knob
    ADC_R_SQL_CH = 11, ///< Band B [SQL] pot, the right OUTER ring
    ADC_L_VOL_CH = 12, ///< Band A [VOL] pot, the left INNER knob
    ADC_L_SQL_CH = 13, ///< Band A [SQL] pot, the left OUTER ring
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
#define CONFIG_DEFAULT_CONTRAST \
    115 /* chosen on the bench; stock init is 0x87 */

/* Screen has adjustable brightness (DAC driven backlight) */
#define CONFIG_SCREEN_BRIGHTNESS

/* Resistive touch panel (touch_ID5100.c) */
#define CONFIG_TOUCH

/* Touch calibration page written by the stock firmware */
#define TOUCH_CAL_ADDR 0x080BF800u
#define TOUCH_CAL_SIGNATURE "DX3484 V0.10-000"

/* GPS module on USART2 (gps_ID5100.cpp) */
#define CONFIG_GPS
#define CONFIG_NMEA_RBUF_SIZE 256

/* Real time clock, kept by the main unit and read over the link */
#define CONFIG_RTC

/* Battery: head is bus-powered from the body, no battery gauge. */
#define CONFIG_BAT_NONE

/* The screens of every digital mode the main unit may run: the main says
 * which it does, and the head offers only those (core/peer) */
#define CONFIG_M17
#define CONFIG_DMR
#define CONFIG_P25
#define CONFIG_DSTAR

/* The message inbox and the APRS station run here, on the main unit's APRS
 * mode (core/peer's packet port): the stations heard, the messages, the
 * beacon from this head's GPS. Small tables: this is an 80 KB part. */
#define CONFIG_MESSAGES
#define CONFIG_MESSAGES_MAX_ENTRIES 24
#define CONFIG_MESSAGES_POOL_BYTES 2048
#define CONFIG_MESSAGES_RX_SLOTS 2
#define CONFIG_APRS
#define CONFIG_STATIONS_MAX 32
#define CONFIG_APRS_TRAFFIC_ENTRIES 12

/* The codeplug, on the main unit, can be written from the head */
#define CONFIG_CPS_WRITE

/* Two receivers: a second tuner, receiving beside the selected one */
#define CONFIG_DUAL_RX

/* TX powers: Low, Mid and High as stock (service manual p.1-2, versions
 * other than TPE), the levels the main unit's calibration carries */
#define CONFIG_TX_POWER_STEPS_MW 5000, 15000, 50000

/* No volume HUD: the [VOL] knobs are pots, their position is the level */
#define CONFIG_VOLUME_HUD 0

/* Settings > Restart into Loader: the main unit restarts into Icom's loader */
#define CONFIG_BOOTLOADER_ENTRY

/* The beeps play on the main unit: timed, so the link's delays and the UI
 * loop's pace do not change their length */
#define CONFIG_BEEP_TIMED

/* The rtx thread runs core/peer, nanopb's decoding included */
#define RTX_THREAD_STKSIZE 2048

#ifdef __cplusplus
}
#endif

#endif /* HWCONFIG_H */
