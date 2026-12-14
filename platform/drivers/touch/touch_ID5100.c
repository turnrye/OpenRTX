/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdlib.h>
#include <string.h>
#include "interfaces/touch.h"
#include "interfaces/delays.h"
#include "peripherals/gpio.h"
#include "hwconfig.h"
#include "drivers/touch/touch_ID5100.h"
#ifdef CONFIG_ID5100_DEBUG
#include "ui_stats_ID5100.h"
#endif

/*
 * ID-5100 head resistive touch panel. The controller (UC6528 in the service
 * manual) talks the ADS7843 serial protocol and is bit-banged on GPIOC like
 * the stock firmware does: commands 0xD0 for X and 0x90 for Y, 12-bit,
 * differential, power-down between conversions so PENIRQ stays armed.
 *
 * Calibration is the stock one: four raw (X, Y) points stored by the stock
 * firmware in the last flash page (TOUCH_CAL_ADDR, signed with
 * TOUCH_CAL_SIGNATURE), or its built-in defaults when the page is blank. The
 * points sit at stock coordinates x = 11 / 308 and y = 35 / 140; the stock
 * firmware then flips both axes (x = 319 - x, y = 151 - y). Its y range is
 * 0-151 for a 128-row panel, so y is scaled by 128/152 here: to be checked
 * on hardware.
 */

enum {
    CMD_X = 0xD0,
    CMD_Y = 0x90,
    MAX_JITTER = 32, ///< Raw counts between two X readings of one sample
};

/* Stock calibration page layout */
struct touchCal {
    uint16_t raw[8];    ///< Raw readings, see touch_init()
    char signature[16]; ///< TOUCH_CAL_SIGNATURE when valid
};

/* Built-in defaults of the stock firmware */
static const uint16_t defaultCal[8] = { 3826, 3594, 305, 3536,
                                        3830, 1135, 307, 1180 };

static int32_t xRawA, xRawB, yRawA, yRawB;
static bool initialised;
static bool haveLast;
static struct touchPoint last;

/* The soft-key strip below the LCD: -1 when no touch, else the zone */
static int8_t stripZone = -1;

#ifdef CONFIG_ID5100_DEBUG
/* Injected touch, set by the link (rtx thread), read by the UI thread */
static volatile bool injected;
static volatile bool injLift; ///< Answer one untouched sample first
static volatile int16_t injX, injY;
static volatile long long injUntil;

void touch_inject(const int16_t x, const int16_t y, const uint16_t holdMs)
{
    injected = false;
    injX = x;
    injY = y;
    injUntil = getTick() + holdMs;
    injLift = true;
    injected = true;
}

/**
 * Answer for an injected touch, if one is in progress.
 *
 * @param point: the injected point while it is held.
 * @param touched: whether it is held.
 * @return true while an injected touch decides the answer.
 */
static bool injectedPoint(struct touchPoint *point, bool *touched)
{
    if (!injected)
        return false;

    /* A touch in progress ends first, as the finger lifts to tap */
    if (injLift) {
        injLift = false;
        *touched = false;
        return true;
    }

    const long long now = getTick();
    if (now < injUntil) {
        point->x = injX;
        point->y = injY;
        *touched = true;
        return true;
    }

    injected = false;
    uiStats_tapReleased((uint32_t)(now - injUntil));
    *touched = false;
    return true;
}
#endif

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

/**
 * Linear map of a raw reading through two calibration points.
 */
static int32_t interp(const int32_t raw, const int32_t rawA, const int32_t rawB,
                      const int32_t outA, const int32_t outB)
{
    if (rawA == rawB)
        return outA;

    return outA + (raw - rawA) * (outB - outA) / (rawB - rawA);
}

static int16_t clamp(const int32_t v, const int16_t size)
{
    if (v < 0)
        return 0;
    if (v >= size)
        return size - 1;

    return v;
}

static void init()
{
    const struct touchCal *cal = (const struct touchCal *)TOUCH_CAL_ADDR;
    const uint16_t *p = defaultCal;

    if (memcmp(cal->signature, TOUCH_CAL_SIGNATURE, 16) == 0)
        p = cal->raw;

    /* Same pairing as the stock firmware */
    xRawA = (p[2] + p[6]) / 2; // stock x = 11
    xRawB = (p[0] + p[4]) / 2; // stock x = 308
    yRawA = (p[5] + p[7]) / 2; // stock y = 35
    yRawB = (p[1] + p[3]) / 2; // stock y = 140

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

#ifdef CONFIG_ID5100_DEBUG
    bool touched;
    if (injectedPoint(point, &touched))
        return touched;
#endif

    if (gpio_readPin(TOUCH_PIRQ) != 0) {
        haveLast = false;
        stripZone = -1;
        return false;
    }

    uint16_t x1 = convert(CMD_X);
    uint16_t y = convert(CMD_Y);
    uint16_t x2 = convert(CMD_X);

    if (gpio_readPin(TOUCH_PIRQ) != 0) {
        haveLast = false;
        stripZone = -1;
        return false;
    }

    /* Still touched but not settled: hold the last position */
    if (abs(x1 - x2) > MAX_JITTER) {
        *point = last;
        return haveLast;
    }

    uint16_t x = (x1 + x2) / 2;

    int32_t sx = 319 - interp(x, xRawA, xRawB, 11, 308);
    int32_t sy = 151 - interp(y, yRawA, yRawB, 35, 140);

    /* The touch panel is taller than the LCD: rows 128-151 are the soft-key
     * strip under the display (the printed labels), not screen rows. A raw
     * all-zero reading is no touch at all (an emulator's unconnected pen
     * reads this), so it is neither a strip zone nor a screen touch. */
    if (x1 == 0 && y == 0) {
        stripZone = -1;
        return false;
    }
    if (sy >= CONFIG_SCREEN_HEIGHT) {
        stripZone = (int8_t)clamp(sx * STRIP_ZONES / 320, STRIP_ZONES);
        return false; // not a screen touch
    }
    stripZone = -1;

    last.x = clamp(sx * CONFIG_SCREEN_WIDTH / 320, CONFIG_SCREEN_WIDTH);
    last.y = clamp(sy * CONFIG_SCREEN_HEIGHT / 152, CONFIG_SCREEN_HEIGHT);
    haveLast = true;

    *point = last;
    return true;
}

int8_t touchId5100_stripZone()
{
    return stripZone;
}

bool touch_cancelled(void)
{
    return false;
}
