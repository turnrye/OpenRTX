/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef HWCONFIG_H
#define HWCONFIG_H

#include "stm32h7xx.h"
#include "pinmap.h"

#ifdef __cplusplus

// Export the HR_C6000 driver only for C++ sources
#include "drivers/baseband/HR_C6000.h"

extern HR_C6000 C6000;

extern "C" {
#endif

enum AdcChannels {
    ADC_VOL_CH = 8,    /* PC5  */
    ADC_VBAT_CH = 3,   /* PA6  */
    ADC_RTX_CH = 15,   /* PA3  */
    ADC_RSSI_CH = 9,   /* PB0  */
    ADC_MIC_CH = 7,    /* PA7  */
    ADC_CTCSS_CH = 14, /* PA2  */
    ADC_VOX_CH = 4,    /* PC4  */
};

extern const struct Adc adc1;
extern const struct spiCustomDevice spiSr;
extern const struct spiCustomDevice det_spi;
extern const struct spiCustomDevice pll_spi;
extern const struct spiDevice flash_spi;
extern const struct spiDevice c6000_spi;
extern const struct spiDevice voc_spi;
extern const struct gpioDev extGpio;
extern const struct ak2365a detector;
extern const struct sky73210 pll;
extern const struct gpsDevice gps;

/* Screen dimensions */
#define CONFIG_SCREEN_WIDTH 160
#define CONFIG_SCREEN_HEIGHT 128

/* Screen pixel format */
#define CONFIG_PIX_FMT_RGB565

/* Draw the screen 16 rows at a time instead of keeping a framebuffer */
#define CONFIG_GFX_BAND_ROWS 16

/* Draw text with the anti-aliased fonts */
#define CONFIG_FONT_AA

/* Screen has adjustable brightness */
#define CONFIG_SCREEN_BRIGHTNESS

/* Battery type */
#define CONFIG_BAT_LIION
#define CONFIG_BAT_NCELLS 2

/* Device supports M17 mode */
#define CONFIG_M17

/* Device supports D-STAR mode, on the M17 baseband path */
#define CONFIG_DSTAR

/* D-STAR acquires on bit patterns: the modem engine builds that path */
#define CONFIG_MODEM_PATTERN

/* P25 modem tuning, measured on the bench */
#define CONFIG_P25_TX_PREAMBLE OpMode_P25::PREAMBLE_KENWOOD_SHORT
#define CONFIG_P25_TX_LEVEL 162
#define CONFIG_P25_TX_INVERT true
#define CONFIG_P25_RX_INVERT false

/* Device supports DMR mode */
#define CONFIG_DMR

/* Device has a GPS chip */
#define CONFIG_GPS
#define CONFIG_GPS_STM32_USART6
#define CONFIG_NMEA_RBUF_SIZE 128

/* Use extended addressing for external flash memory */
#define CONFIG_W25Qx_EXT_ADDR

/* Device has a vibration motor */
#define CONFIG_VIBRATION

/* Microphone audio input */
#define CONFIG_MIC_GAIN 45
#define CONFIG_MIC_OVERSAMPLE 6
#define CONFIG_MIC_AGC
/* Its usual talker arrives about 15 dB under the AGC's target at gain 32 */
#define CONFIG_MIC_AGC_START_DB 12.0f

/* CAT control over the USB virtual COM port */
#define CONFIG_CAT

/* TEST ONLY: software entry into the Connect Systems bootloader's robot mode */
#define CONFIG_BOOTLOADER_ENTRY
extern const struct chardev_ops cat_chardev;

/* Decoded voice gain, so M17 plays as loud as FM */
#define CONFIG_CODEC_DECODE_GAIN 2

#ifdef __cplusplus
}
#endif

/* Message inbox, M17 SMS, DMR text messages and P25 SMS. */
#define CONFIG_MESSAGES
#define CONFIG_MESSAGES_MAX_ENTRIES 64
#define CONFIG_MESSAGES_POOL_BYTES 6400
#define CONFIG_M17_SMS
#define CONFIG_DMR_TEXT
#define CONFIG_P25_SMS

/* Station list: stations heard on any carrier, in RAM. */
#define CONFIG_STATIONS
#define CONFIG_STATIONS_MAX 64

/* Keypad keys */
#define CONFIG_KBD_HAS_NUMERIC
#define CONFIG_KBD_SPACE_ON_HASH

#endif /* HWCONFIG_H */
