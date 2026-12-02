/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/volume.h"
#include "hwconfig.h"

/*
 * Minimum change of the averaged knob reading, in steps of the 0 - 255 volume
 * scale, before the published level follows it. Four steps are about 1.5% of
 * the scale: enough to absorb ADC and supply noise on a still knob, far less
 * than a deliberate turn, which sweeps tens of steps.
 */
#ifndef CONFIG_VOLUME_HYSTERESIS
#define CONFIG_VOLUME_HYSTERESIS 4
#endif

#define VOLUME_MAX 255

void volume_init(struct volumeFilter *filter, uint8_t sample)
{
    filter->average = sample;
    filter->level = sample;
}

bool volume_update(struct volumeFilter *filter, uint8_t sample)
{
    /*
     * 50% average between the previous value and the new reading, rounded
     * towards the reading so that the average can reach both ends of the
     * scale.
     */
    uint16_t sum = filter->average + sample;
    if (sample > filter->average)
        sum += 1;

    filter->average = sum / 2;

    const uint8_t average = filter->average;
    const uint8_t level = filter->level;
    const uint8_t delta = (average > level) ? (average - level) :
                                              (level - average);
    const bool atEnd = (average == 0) || (average == VOLUME_MAX);

    if ((delta == 0) || ((delta < CONFIG_VOLUME_HYSTERESIS) && !atEnd))
        return false;

    filter->level = average;
    return true;
}
