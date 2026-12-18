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
    // The TX bands, as txAllowed() (stock's wide table)
    .uhf_maxFreq = 470,
    .uhf_minFreq = 400,
    .vhf_maxFreq = 174,
    .vhf_minFreq = 137,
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
    /* Through the DSP's PCM player, the only way to the speaker */
    dspHost_toneStart(freq);
}

void platform_beepStop()
{
    dspHost_toneStop();
}

/* The voice prompts run on the head, which sends their beeps as tone
 * events (dspHost_toneEvent()): the main's own beeper is the tones' alone
 * (core/tones.h), which ask it here */
bool vp_beepBusy()
{
    return false;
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
