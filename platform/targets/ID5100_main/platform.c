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
#include "hwconfig.h"
#include "adc_rx610.h"
#include "power.h"
#include "dsp_host.h"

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
    rtcI2c_init();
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

uint8_t platform_getVolumeLevel()
{
    return 0;
}

int8_t platform_getChSelector()
{
    return 0;
}

/**
 * MIC_PTT (P86), HIGH when pressed.
 *
 * The mic's PTT switch (J100.4 shorted to GND) turns the Q102 inverter OFF,
 * and R324 (100k to 3.29 V) pulls the sense node HIGH; idle or no mic, Q102
 * is ON and holds the node LOW (stock FUN_fff39e1a reads it the same way).
 * This is the opposite of H_PTT (P84, the Bluetooth unit's PTT), which is
 * active-low.
 */
bool platform_getPttStatus()
{
    return (PORT_PORT(8) & 0x40) != 0;
}

/**
 * The HM-207's key line (J100.2, MICU/D): one wire, resistance-coded, read
 * on AN15 (P97). Each key loads the 4.7 k pull-up differently.
 *
 * Thresholds are stock's (FUN_fff3f6b8):
 *   < 62    key #3 (the heaviest load)
 *   62-123  key #2
 *   124-774 invalid / a key transition
 *   775-898 mic present, no key pressed
 *   >= 899  no mic / the line high
 *
 * @return 0 (no key), 2 or 3 (a key is held), or -1 (no mic).
 */
int platform_getMicKey()
{
    unsigned v = adc_rx610_read(15);

    if (v >= 899)
        return -1; // no mic
    if (v >= 775)
        return 0;  // mic present, no key
    if (v >= 124)
        return 0;  // between keys: treat as no key
    if (v >= 62)
        return 2;
    return 3;
}

/**
 * The mic audio level: the VOX comparator's drive (AN9, P91), 8-bit.
 */
uint8_t platform_getMicLevel()
{
    return adc_rx610_read(9) >> 2;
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
    /* The beep is the stock announcer clip on the DSP (dsp_host.c): the
     * C5517 link has no tone opcode, so freq is ignored -- OpenRTX's
     * beep frequencies cannot be reproduced with the stock DSP firmware.
     * The announcer level that would map the beep volume lives in the
     * head's settings and does not ride the link yet, so the stock
     * default level (index 7, 0 dB) plays until a beep link message
     * carries it; a dead DSP refuses the arm silently. */
    (void)freq;
    dspHost_beep(DSP_BEEP_LEVEL_DEFAULT);
}

void platform_beepStop()
{
    /* Nothing to stop: the clip plays to its end (38 frames, ~380 ms)
     * and the announcer protocol has no abort command. */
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
