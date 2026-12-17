/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <drivers/ADC/adc_stm32.h>
#include <drivers/backlight/backlight.h>
#include <interfaces/delays.h>
#include <interfaces/platform.h>
#include <interfaces/nvmem.h>
#include <peripherals/gpio.h>
#include <hwconfig.h>
#include "chardev_stm32f1.h"
#include "core/gps.h"
#include "core/peer.h"
#include "drivers/GPS/gps_ID5100.h"
#include "drivers/touch/touch_ID5100.h"
#include "icom_loader.h"
#include "id5100_ports.h"
#ifdef CONFIG_UI_STATS
#include "ui_stats_ID5100.h"
#endif

/*
 * The head is core/peer's UI: the radio, the settings that belong to it, the
 * codeplug, the clock, the supply and the PTT are on the main unit.
 */

enum {
    LINK_BAUD = 38400,
    LINK_RATE = LINK_BAUD / 10, ///< 8N1
    POTS_MS = 100,              ///< The pots, ten times a second
    STATS_MS = 1000,            ///< Debug heads: UI timing, once a second
};

static const struct gpsDevice gps = {
    .priv = NULL,
    .enable = gpsId5100_enable,
    .disable = gpsId5100_disable,
    .getSentence = gpsId5100_getNmeaSentence,
};

/* The whole receive range, 118-174 and 375-550 MHz (service manual p.1-1);
 * the main unit refuses TX outside 137-174 / 400-470 MHz. */
static const hwInfo_t hwInfo = {
    .vhf_maxFreq = 174,
    .vhf_minFreq = 118,
    .vhf_band = 1,
    .uhf_maxFreq = 550,
    .uhf_minFreq = 375,
    .uhf_band = 1,
    .hw_version = 0,
    .flags = 0,
    .name = "ID-5100",
};

static const struct chardevStm32f1Cfg mainCfg = {
    .baudrate = LINK_BAUD,
};

static const struct chardev mainDev = {
    .config = &mainCfg,
    .data = NULL,
    .api = &chardevStm32f1_api,
};

static const struct peerLink links[] = {
    { .dev = &mainDev, .rate = LINK_RATE, .flags = 0, .area = 0 },
};

/**
 * Read a pot, 12-bit, as an 8-bit knob.
 *
 * @param ch: ADC channel.
 * @return knob position, 0-255.
 */
static uint8_t pot(uint8_t ch)
{
    return adc_getRawSample(&adc1, ch) >> 4;
}

/**
 * Every tick of the peer thread: the four pots are the main unit's controls,
 * each concentric knob an INNER [VOL] and an OUTER [SQL].
 */
static void poll(long long now)
{
    static long long potsAt;
    if ((now - potsAt) >= POTS_MS) {
        peer_setValue(PEER_KNOB_VOL, pot(ADC_L_VOL_CH));
        peer_setValue(PEER_KNOB_VOL_B, pot(ADC_R_VOL_CH));
        peer_setValue(PEER_KNOB_SQL, pot(ADC_L_SQL_CH));
        peer_setValue(PEER_KNOB_SQL_B, pot(ADC_R_SQL_CH));
        potsAt = now;
    }

#ifdef CONFIG_UI_STATS
    static long long statsAt;
    static uint8_t body[96];
    if ((now - statsAt) >= STATS_MS) {
        peer_sendTarget(ID5100_PORT_DEBUG_STATS, body, uiStats_report(body));
        statsAt = now;
    }
#else
    (void)now;
#endif
}

/** The main unit sends the head to Icom's loader, to update it. */
static void onFrame(uint8_t port, const uint8_t *payload, size_t len)
{
    switch (port) {
        case ID5100_PORT_LOADER:
            icomLoader_enter();
            break;

#ifdef CONFIG_ID5100_DEBUG
        case ID5100_PORT_DEBUG_TAP:
            if (len >= 6)
                touch_inject(payload[0] | (payload[1] << 8),
                             payload[2] | (payload[3] << 8),
                             payload[4] | (payload[5] << 8));
            break;
#endif

        default:
            (void)payload;
            (void)len;
            break;
    }
}

static const struct peerTarget target = {
    .poll = poll,
    .onValue = NULL,
    .onSetTime = NULL,
    .onFrame = onFrame,
    .onConfigure = NULL,
    .store = NULL,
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

    /* The link first: the settings are read from the main unit */
    chardev_init(&mainDev);
    peer_init(links, 1, &target);
    nvm_init();
}

void platform_enterBootloader()
{
    /* Settings > Restart into Loader: ask the main unit to reset itself
     * into Icom's update loader, ready for the flasher over [DATA] */
    peer_sendTarget(ID5100_PORT_LOADER, NULL, 0);
}

void platform_terminate()
{
    /* state_terminate() has saved the settings: get them to the main unit
     * before it powers down, then say so */
    peer_shutdown();
    gpsId5100_terminate();
    backlight_terminate();
    adcStm32_terminate(&adc1);
}

uint16_t platform_getVbat()
{
    return (uint16_t)peer_value(PEER_VBAT);
}

uint8_t platform_getMicLevel()
{
    return (uint8_t)peer_value(PEER_MIC_LEVEL);
}

uint8_t platform_getVolumeLevel()
{
    /* Band A [VOL] pot, the left knob's INNER control */
    return pot(ADC_L_VOL_CH);
}

int8_t platform_getChSelector()
{
    return 0;
}

bool platform_getPttStatus()
{
    /* PTT is wired to the main unit */
    return peer_value(PEER_PTT) != 0;
}

bool platform_pwrButtonStatus()
{
    /* The power key is wired to the main unit, which says when it is off */
    return peer_powerOffAsked() == false;
}

void platform_ledOn(led_t led)
{
    (void)led;
}

void platform_ledOff(led_t led)
{
    (void)led;
}

/** A tone change, played by the main unit: the head has no audio of its
 *  own. With the head's time: the main keeps the timing, not the link's */
static void beep(uint16_t freq, long long at)
{
    const uint16_t t = (uint16_t)at;
    const uint8_t payload[4] = { (uint8_t)freq, (uint8_t)(freq >> 8),
                                 (uint8_t)t, (uint8_t)(t >> 8) };
    peer_sendTarget(ID5100_PORT_BEEP, payload, sizeof(payload));
}

void platform_beepStart(uint16_t freq)
{
    beep(freq, getTick());
}

void platform_beepStop()
{
    beep(0, getTick());
}

void platform_beepTimed(uint16_t freq, long long start, uint16_t ms)
{
    beep(freq, start);
    beep(0, start + ms);
}

datetime_t platform_getCurrentTime()
{
    /* The RTC is on the main unit */
    datetime_t t = { 0 };
    peer_getTime(&t);
    return t;
}

void platform_setTime(datetime_t t)
{
    peer_setTime(&t);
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
