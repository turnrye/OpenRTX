/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TOUCH_H
#define TOUCH_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A position on the touch panel, in display pixels.
 */
struct touchPoint {
    int16_t x; ///< Column
    int16_t y; ///< Row
};

/**
 * Read the touch panel of a target defining CONFIG_TOUCH. A touch shorter
 * than the time between two calls is still reported, once.
 *
 * @param point: filled with the touched position, when touched.
 * @return true while the panel is touched.
 */
bool touch_getPoint(struct touchPoint *point);

/**
 * The soft-key strip below the LCD (touch rows 128-151, the printed labels).
 *
 * @return the zone 0-4 while a touch is in the strip, -1 when the touch is on
 * the screen or there is none. Valid after touch_getPoint().
 */
int8_t touch_stripZone();

/**
 * Check whether the touch last reported ended without the finger lifting, as
 * when the device hosting the panel takes it for a gesture of its own. Such a
 * touch is not a tap. Reading it clears it.
 *
 * @return true if the touch was cancelled.
 */
bool touch_cancelled(void);

#ifdef __cplusplus
}
#endif

#endif /* TOUCH_H */
