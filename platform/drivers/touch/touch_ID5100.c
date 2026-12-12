/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdlib.h>
#include "interfaces/touch.h"
#include "interfaces/delays.h"
#include "peripherals/gpio.h"
#include "hwconfig.h"

/*
 * ID-5100 head resistive touch panel. The controller (UC6528 in the service
 * manual) talks the ADS7843 serial protocol and is bit-banged on GPIOC like
 * the stock firmware does: commands 0xD0 for X and 0x90 for Y, 12-bit,
 * differential, power-down between conversions so PENIRQ stays armed.
 *
 * The stock firmware maps x = 319 - scale(raw X) and y = 151 - scale(raw Y),
 * with a calibration held by the main unit. TOUCH_RAW_* in hwconfig.h are
 * placeholders until the panel is measured.
 */

enum {
    CMD_X = 0xD0,
    CMD_Y = 0x90,
    MAX_JITTER = 32, ///< Raw counts between two X readings of one sample
};

static bool initialised;
static bool haveLast;
static struct touchPoint last;

static void writeBit(const bool bit)
{
    if (bit)
        gpio_setPin(TOUCH_DIN);
    else
        gpio_clearPin(TOUCH_DIN);

    delayUs(1);
    gpio_setPin(TOUCH_CLK);
    delayUs(1);
    gpio_clearPin(TOUCH_CLK);
}

static uint16_t convert(const uint8_t cmd)
{
    gpio_clearPin(TOUCH_CS);

    for (int8_t i = 7; i >= 0; i--)
        writeBit((cmd >> i) & 0x01);

    gpio_clearPin(TOUCH_DIN);

    /* BUSY rises then falls around the conversion; bounded waits */
    for (uint16_t t = 0; (gpio_readPin(TOUCH_BUSY) == 0) && (t < 100); t++)
        delayUs(1);

    gpio_setPin(TOUCH_CLK);
    delayUs(1);
    gpio_clearPin(TOUCH_CLK);

    for (uint16_t t = 0; (gpio_readPin(TOUCH_BUSY) != 0) && (t < 100); t++)
        delayUs(1);

    uint16_t value = 0;
    for (uint8_t i = 0; i < 12; i++) {
        gpio_setPin(TOUCH_CLK);
        delayUs(1);
        value = (value << 1) | gpio_readPin(TOUCH_DOUT);
        gpio_clearPin(TOUCH_CLK);
        delayUs(1);
    }

    gpio_setPin(TOUCH_CS);
    return value;
}

static int16_t scale(const uint16_t raw, const int32_t rawMin,
                     const int32_t rawMax, const int16_t size)
{
    int32_t v = ((int32_t)raw - rawMin) * size / (rawMax - rawMin);

    if (v < 0)
        v = 0;
    if (v >= size)
        v = size - 1;

    return v;
}

static void init()
{
    gpio_setPin(TOUCH_CS);
    gpio_clearPin(TOUCH_CLK);
    gpio_clearPin(TOUCH_DIN);
    gpio_setMode(TOUCH_CS, OUTPUT);
    gpio_setMode(TOUCH_CLK, OUTPUT);
    gpio_setMode(TOUCH_DIN, OUTPUT);
    gpio_setMode(TOUCH_BUSY, INPUT);
    gpio_setMode(TOUCH_PIRQ, INPUT);
    gpio_setMode(TOUCH_DOUT, INPUT);

    initialised = true;
}

bool touch_getPoint(struct touchPoint *point)
{
    if (!initialised)
        init();

    if (gpio_readPin(TOUCH_PIRQ) != 0) {
        haveLast = false;
        return false;
    }

    uint16_t x1 = convert(CMD_X);
    uint16_t y = convert(CMD_Y);
    uint16_t x2 = convert(CMD_X);

    if (gpio_readPin(TOUCH_PIRQ) != 0) {
        haveLast = false;
        return false;
    }

    /* Still touched but not settled: hold the last position */
    if (abs(x1 - x2) > MAX_JITTER) {
        *point = last;
        return haveLast;
    }

    uint16_t x = (x1 + x2) / 2;

    last.x = CONFIG_SCREEN_WIDTH - 1
           - scale(x, TOUCH_RAW_X_MIN, TOUCH_RAW_X_MAX, CONFIG_SCREEN_WIDTH);
    last.y = CONFIG_SCREEN_HEIGHT - 1
           - scale(y, TOUCH_RAW_Y_MIN, TOUCH_RAW_Y_MAX, CONFIG_SCREEN_HEIGHT);
    haveLast = true;

    *point = last;
    return true;
}

bool touch_cancelled(void)
{
    return false;
}
