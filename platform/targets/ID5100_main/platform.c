/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdint.h>
#include <stdbool.h>
#include "interfaces/platform.h"
#include "interfaces/arch_registers.h"
#include "peripherals/rtc.h"
#include "adc_rx610.h"
#include "power.h"

static const hwInfo_t hwInfo = {
    .name = "ID-5100",
    .hw_version = 0,
    .uhf_band = 1,
    .vhf_band = 1,
    .uhf_maxFreq = 450,
    .uhf_minFreq = 420,
    .vhf_maxFreq = 148,
    .vhf_minFreq = 144,
};

void platform_init()
{
    rtc_init();
}

/** Power off by the key or the head's SHUTDOWN; does not return. */
void platform_terminate()
{
    power_off();
}

/**
 * Supply voltage from VIN (AN8). Full scale from one bench point (14.15 V at the
 * supply read 11.20 V with the old 20 V guess); a second point would separate
 * the divider ratio from any diode drop ahead of it.
 */
uint16_t platform_getVbat()
{
    return (uint16_t)((adc_rx610_read(8) * 25270u) / 1023u);
}

uint8_t platform_getMicLevel()
{
    return 0;
}

uint8_t platform_getVolumeLevel()
{
    return 0;
}

int8_t platform_getChSelector()
{
    return 0;
}

/** MIC_PTT (P86), low when pressed. */
bool platform_getPttStatus()
{
    return (PORT_PORT(8) & 0x40) == 0;
}

bool platform_pwrButtonStatus()
{
    return true;
}

void platform_ledOn(led_t led)
{
    (void)led;
}

void platform_ledOff(led_t led)
{
    (void)led;
}

void platform_beepStart(uint16_t freq)
{
    (void)freq;
}

void platform_beepStop()
{
}

datetime_t platform_getCurrentTime()
{
    return rtc_getTime();
}

void platform_setTime(datetime_t t)
{
    rtc_setTime(t);
}

const hwInfo_t *platform_getHwInfo()
{
    return &hwInfo;
}
