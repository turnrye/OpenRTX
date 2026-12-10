/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef HWCONFIG_H
#define HWCONFIG_H

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pwm.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "drivers/baseband/BK4819.h"
#include "pinmap.h"

/*
 * Display properties are encoded in the devicetree
 */
#define DISPLAY DT_CHOSEN(zephyr_display)
#define CONFIG_SCREEN_WIDTH DT_PROP(DISPLAY, width)
#define CONFIG_SCREEN_HEIGHT DT_PROP(DISPLAY, height)

/* The ST7735R takes RGB565 pixels with the high byte first */
#define CONFIG_PIX_FMT_RGB565
#define CONFIG_PIX_FMT_RGB565_BE

/* Framebuffer in PSRAM, to save SRAM */
#define CONFIG_FB_SECTION ".psram_section"

/* Screen has adjustable brightness */
#define CONFIG_SCREEN_BRIGHTNESS

/* Battery type */
#define CONFIG_BAT_LIION
#define CONFIG_BAT_NCELLS 2

/* ADC channels */
enum AdcChannels {
    ADC_CHARGE_CH = 1, ///< Charge detection.
    ADC_VBAT_CH = 2,   ///< Battery voltage, pin B08.
};

#define CONFIG_M17

/* Device supports D-STAR mode, on the M17 baseband path */
#define CONFIG_DSTAR

/* Message inbox and M17 SMS. */
#define CONFIG_MESSAGES
#define CONFIG_M17_SMS

/* The PA can be switched off between the bursts of a TDMA transmission */
#define CONFIG_RADIO_PA_KEYING

/*
 * With DMR (CMake option C62_DMR): DMR text messages in the inbox, and the
 * station list of the stations heard.
 */
#ifdef CONFIG_DMR
#define CONFIG_DMR_TEXT
#define CONFIG_STATIONS
#endif

/*
 * DMR voice through a vocoder image the user makes with
 * scripts/dmr_vocoder_tool.py and flashes to the dmr_vocoder partition,
 * read through the XIP window of the SPI flash. Without one the PTT is
 * refused in DMR and received voice is not played.
 */
#define CONFIG_DMR_CODEC_IMAGE
#define CONFIG_DMR_CODEC_IMAGE_ADDR \
    (DT_REG_ADDR(DT_NODELABEL(flash0)) + DT_REG_ADDR(DT_NODELABEL(dmr_vocoder)))
#define CONFIG_DMR_CODEC_IMAGE_SIZE DT_REG_SIZE(DT_NODELABEL(dmr_vocoder))

/*
 * Delay from a baseband chunk starting to play, as the output stream reports
 * it, to its samples at the antenna, and from the antenna to the receiver
 * getting the samples: the DSP buffering. Measured off air by Lieven AI5US in
 * TDMA direct mode on the first C62 port, with the PA keyed around the
 * bursts and against the slots of an AnyTone. The restacked codec filters
 * the 8 and 24 kHz streams, which may move them: measure them again.
 */
#define CONFIG_BASEBAND_TX_DELAY_US 32900
#define CONFIG_BASEBAND_RX_DELAY_US 3900

/* The baseband path turns the transmitted baseband over, as for M17 */
#define CONFIG_BASEBAND_TX_INVERT 1

/* Software gain of the M17 microphone input, set for the codec's mic gains */
#define CONFIG_MIC_GAIN 13

/* GPIO controllers, for the pins driven through the gpioPin API */
extern const struct gpioDev GpioA;
extern const struct gpioDev GpioB;

/* BK4819 and its GPIOs */
extern const struct BK4819 c62_bk4819;
extern const struct gpioDev c62_bk4819_gpio;

/* CSK6 codec gains: mic and speaker on the left, BK4819 on the right */
extern const struct csk6codecCfg c62_codecCfg;

extern const struct gpio_dt_spec speaker_enable;
extern const struct gpio_dt_spec dtmf_enable;
extern const struct gpio_dt_spec button_ptt;
extern const struct gpio_dt_spec led_white;
extern const struct gpio_dt_spec led_green;
extern const struct gpio_dt_spec led_keyboard;
extern const struct pwm_dt_spec pwm_lcd_backlight;
extern const struct pwm_dt_spec pwm_rf_apc;
extern const struct device *adc_dev;

#ifdef __cplusplus
}
#endif

#endif /* HWCONFIG_H */
