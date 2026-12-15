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
