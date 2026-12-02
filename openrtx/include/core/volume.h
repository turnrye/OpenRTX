/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VOLUME_H
#define VOLUME_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Smoothing and hysteresis for the volume knob reading, on the 0 - 255 scale
 * of platform_getVolumeLevel().
 */
struct volumeFilter {
    uint8_t average; ///< Running average of the knob readings.
    uint8_t level;   ///< Volume level published to the rest of the firmware.
};

/**
 * Start the filter from a first knob reading, publishing it as the level.
 *
 * @param filter: filter to initialise.
 * @param sample: knob reading, 0 - 255.
 */
void volume_init(struct volumeFilter *filter, uint8_t sample);

/**
 * Feed a new knob reading into the filter. The reading is averaged with the
 * previous ones, and the published level follows the average only once it has
 * moved by at least CONFIG_VOLUME_HYSTERESIS steps, or reached either end of
 * the scale. Small jitter of a still knob thus leaves the level untouched.
 *
 * @param filter: filter to update.
 * @param sample: knob reading, 0 - 255.
 * @return true when the published level changed.
 */
bool volume_update(struct volumeFilter *filter, uint8_t sample);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // VOLUME_H
