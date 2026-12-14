/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TOUCH_ID5100_H
#define TOUCH_ID5100_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The soft keys printed under the LCD, left to right, as the strip's zones.
 */
enum touchId5100Strip {
    STRIP_MENU = 0,
    STRIP_HOME = 1,
    STRIP_DR = 2,
    STRIP_QUICK = 3,
    STRIP_ZONES = 4, ///< Number of zones, of equal width
};

/**
 * The soft-key strip below the LCD (touch rows 128-151, the printed labels):
 * keys, not screen touches. Valid after touch_getPoint().
 *
 * @return the zone (enum touchId5100Strip) while a touch is in the strip, -1
 * when the touch is on the screen or there is none.
 */
int8_t touchId5100_stripZone();

/**
 * Inject a touch, as if the panel were pressed at a point and released after
 * a time. Debug builds only (CONFIG_ID5100_DEBUG).
 *
 * @param x: column, in screen coordinates.
 * @param y: row, in screen coordinates.
 * @param holdMs: how long the point is held.
 */
void touch_inject(int16_t x, int16_t y, uint16_t holdMs);

#ifdef __cplusplus
}
#endif

#endif /* TOUCH_ID5100_H */
