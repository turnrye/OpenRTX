/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <drivers/ADC/adc_stm32.h>
#include <drivers/backlight/backlight.h>
#include <interfaces/platform.h>
#include <interfaces/nvmem.h>
#include <peripherals/gpio.h>
#include <hwconfig.h>
#include "rtx_ID5100_proxy.h"
#include "id5100_link.h"
#include "store_ID5100_head.h"
#include "drivers/GPS/gps_ID5100.h"
#include "core/gps.h"

static const struct gpsDevice gps = {
    .priv = NULL,
    .enable = gpsId5100_enable,
    .disable = gpsId5100_disable,
    .getSentence = gpsId5100_getNmeaSentence,
};

static const hwInfo_t hwInfo = {
    .vhf_maxFreq = 174,
    .vhf_minFreq = 136,
    .vhf_band = 1,
    .uhf_maxFreq = 480,
    .uhf_minFreq = 400,
    .uhf_band = 1,
    .hw_version = 0,
    .flags = 0,
    .name = "ID-5100",
};

/**
 * Put every GPIO in the state the stock firmware programs at reset, see
 * pinmap.h. ODR goes first so that outputs come up at their idle level.
 */
static void initPins()
{
    GPIOA->ODR = HEAD_GPIOA_ODR;
    GPIOA->CRL = HEAD_GPIOA_CRL;
    GPIOA->CRH = HEAD_GPIOA_CRH;
    GPIOB->ODR = HEAD_GPIOB_ODR;
    GPIOB->CRL = HEAD_GPIOB_CRL;
    GPIOB->CRH = HEAD_GPIOB_CRH;
    GPIOC->ODR = HEAD_GPIOC_ODR;
    GPIOC->CRL = HEAD_GPIOC_CRL;
    GPIOC->CRH = HEAD_GPIOC_CRH;
    GPIOD->ODR = HEAD_GPIOD_ODR;
    GPIOD->CRL = HEAD_GPIOD_CRL;
    GPIOD->CRH = HEAD_GPIOD_CRH;
    GPIOE->ODR = HEAD_GPIOE_ODR;
    GPIOE->CRL = HEAD_GPIOE_CRL;
    GPIOE->CRH = HEAD_GPIOE_CRH;

    /* GPS unpowered (GPSC high) until enabled */
    gpio_setPin(GPS_PWR);
    gpio_setMode(GPS_PWR, OUTPUT);
}

void platform_init()
{
    initPins();
    adcStm32_init(&adc1);
    backlight_init();
    nvm_init();
}

void platform_enterBootloader()
{
    /* Settings > Restart into Loader: ask the main unit to reset itself
     * into Icom's update loader, ready for the flasher over [DATA]. The
     * frame goes out before the main's watchdog reset can take the link
     * down. */
    rtxProxy_send(LINK_ENTER_LOADER, NULL, 0);
}

void platform_terminate()
{
    /* state_terminate() has saved the settings and the VFO into the NVM
     * mirror: get them to the main unit before it powers down */
    id5100Store_flush(1000);
    rtxProxy_shutdown();
    gpsId5100_terminate();
    backlight_terminate();
    adcStm32_terminate(&adc1);
}

uint16_t platform_getVbat()
{
    return rtxProxy_getVbat();
}

uint8_t platform_getMicLevel()
{
    return rtxProxy_getMicLevel();
}

uint8_t platform_getVolumeLevel()
{
    /* Band A [VOL] pot, the left knob's INNER control, 12-bit -> 8-bit */
    return adc_getRawSample(&adc1, ADC_L_VOL_CH) >> 4;
}

uint8_t platform_getVolumeLevelB()
{
    /* Band B [VOL] pot, the right knob's INNER control */
    return adc_getRawSample(&adc1, ADC_R_VOL_CH) >> 4;
}

uint8_t platform_getSqlLevel()
{
    /* Band A [SQL] pot, the left knob's OUTER ring */
    return adc_getRawSample(&adc1, ADC_L_SQL_CH) >> 4;
}

uint8_t platform_getSqlLevelB()
{
    /* Band B [SQL] pot, the right knob's OUTER ring */
    return adc_getRawSample(&adc1, ADC_R_SQL_CH) >> 4;
}

int8_t platform_getChSelector()
{
    return 0;
}

bool platform_getPttStatus()
{
    /* PTT is wired to the main unit */
    return rtxProxy_getPtt();
}

bool platform_pwrButtonStatus()
{
    /* The power key is wired to the main unit, which sends POWER_OFF */
    return rtxProxy_powerOff() == false;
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
    /* The RTC is on the main unit */
    datetime_t t = { 0 };
    rtxProxy_getTime(&t);
    return t;
}

void platform_setTime(datetime_t t)
{
    rtxProxy_setTime(t);
}

const struct gpsDevice *platform_initGps()
{
    gpsId5100_init();
    return &gps;
}

const hwInfo_t *platform_getHwInfo()
{
    return &hwInfo;
}
