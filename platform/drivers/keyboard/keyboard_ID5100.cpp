/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdint.h>
#include <stdbool.h>
#include "peripherals/gpio.h"
#include "interfaces/delays.h"
extern "C" {
#include "interfaces/keyboard.h"
}
#include "hwconfig.h"

/*
 * Icom ID-5100 head input driver.
 *
 * The head has no discrete keys: the front panel is two rotary encoders
 * (Band A/B [DIAL]), four potentiometers (read by platform.c) and a resistive
 * touch panel. They are mapped onto OpenRTX keys as follows:
 *
 *   Band B (right) [DIAL]  -> KNOB_LEFT / KNOB_RIGHT
 *   Band A (left)  [DIAL]  -> KEY_UP / KEY_DOWN, one event per detent
 *   touch, left half       -> KEY_ESC
 *   touch, right half      -> KEY_ENTER
 *
 * Encoders: sampled at 1kHz from TIM6, as the stock firmware does, and
 * decoded as full quadrature; one count is four transitions. Direction and
 * transitions per detent are not verified on hardware yet.
 *
 * Touch: ADS7843-style controller, bit-banged exactly like the stock code
 * (commands 0xD0 for X, 0x90 for Y, 12-bit differential). The stock firmware
 * maps screen x = 319 - scale(raw X), so a low raw X is the right side of the
 * screen. The scale comes from a calibration held by the main unit, so the
 * left/right split on raw X midscale is an approximation.
 */

static volatile int16_t dialCount[2]; // 0 = Band A (left), 1 = Band B (right)
static volatile uint8_t dialState[2];
static int16_t lastCount[2];

/* Quadrature transition table, index = (old << 2) | new, state = A << 1 | B */
static const int8_t qdecTable[16] = {
    0, -1, +1, 0, +1, 0, 0, -1, -1, 0, 0, +1, 0, +1, -1, 0,
};

static volatile int8_t dialQuarter[2];

static uint8_t readDial(const uint8_t which)
{
    if (which == 0)
        return (gpio_readPin(L_DIAL_A) << 1) | gpio_readPin(L_DIAL_B);

    return (gpio_readPin(R_DIAL_A) << 1) | gpio_readPin(R_DIAL_B);
}

/**
 * \internal
 * TIM6 interrupt, 1kHz encoder sampling. Does not wake any thread.
 */
void TIM6_IRQHandler()
{
    TIM6->SR = 0;

    for (uint8_t i = 0; i < 2; i++) {
        uint8_t now = readDial(i);
        int8_t step = qdecTable[(dialState[i] << 2) | now];
        dialState[i] = now;

        if (step == 0)
            continue;

        dialQuarter[i] += step;
        if (dialQuarter[i] >= 4) {
            dialQuarter[i] = 0;
            dialCount[i]++;
        } else if (dialQuarter[i] <= -4) {
            dialQuarter[i] = 0;
            dialCount[i]--;
        }
    }
}

/**
 * Clock one bit out on the touch controller serial interface.
 */
static void touchWriteBit(const bool bit)
{
    if (bit)
        gpio_setPin(TOUCH_DIN);
    else
        gpio_clearPin(TOUCH_DIN);

    delayUs(1);
    gpio_setPin(TOUCH_CLK);
    delayUs(1);
    gpio_clearPin(TOUCH_CLK);
}

/**
 * Run one 12-bit conversion on the touch controller.
 *
 * @param cmd: control byte.
 * @return the 12-bit conversion result.
 */
static uint16_t touchConvert(const uint8_t cmd)
{
    gpio_clearPin(TOUCH_CS);

    for (int8_t i = 7; i >= 0; i--)
        touchWriteBit((cmd >> i) & 0x01);

    gpio_clearPin(TOUCH_DIN);

    /* Wait for BUSY to rise and fall, bounded */
    for (uint16_t t = 0; (gpio_readPin(TOUCH_BUSY) == 0) && (t < 100); t++)
        delayUs(1);

    gpio_setPin(TOUCH_CLK);
    delayUs(1);
    gpio_clearPin(TOUCH_CLK);

    for (uint16_t t = 0; (gpio_readPin(TOUCH_BUSY) != 0) && (t < 100); t++)
        delayUs(1);

    uint16_t value = 0;
    for (uint8_t i = 0; i < 12; i++) {
        gpio_setPin(TOUCH_CLK);
        delayUs(1);
        value = (value << 1) | gpio_readPin(TOUCH_DOUT);
        gpio_clearPin(TOUCH_CLK);
        delayUs(1);
    }

    gpio_setPin(TOUCH_CS);
    return value;
}

void kbd_init()
{
    gpio_setMode(L_DIAL_A, INPUT_PULL_UP);
    gpio_setMode(L_DIAL_B, INPUT_PULL_UP);
    gpio_setMode(R_DIAL_A, INPUT_PULL_UP);
    gpio_setMode(R_DIAL_B, INPUT_PULL_UP);

    gpio_setPin(TOUCH_CS);
    gpio_clearPin(TOUCH_CLK);
    gpio_clearPin(TOUCH_DIN);
    gpio_setMode(TOUCH_CS, OUTPUT);
    gpio_setMode(TOUCH_CLK, OUTPUT);
    gpio_setMode(TOUCH_DIN, OUTPUT);
    gpio_setMode(TOUCH_BUSY, INPUT);
    gpio_setMode(TOUCH_PIRQ, INPUT);
    gpio_setMode(TOUCH_DOUT, INPUT);

    for (uint8_t i = 0; i < 2; i++) {
        dialState[i] = readDial(i);
        dialQuarter[i] = 0;
        dialCount[i] = 0;
        lastCount[i] = 0;
    }

    /* TIM6: 1MHz count, 1kHz update interrupt */
    RCC->APB1ENR |= RCC_APB1ENR_TIM6EN;
    __DSB();

    TIM6->PSC = (SystemCoreClock / 1000000) - 1;
    TIM6->ARR = 999;
    TIM6->EGR = TIM_EGR_UG;
    TIM6->SR = 0;
    TIM6->DIER = TIM_DIER_UIE;
    TIM6->CR1 = TIM_CR1_CEN;

    NVIC_SetPriority(TIM6_IRQn, 14);
    NVIC_ClearPendingIRQ(TIM6_IRQn);
    NVIC_EnableIRQ(TIM6_IRQn);
}

void kbd_terminate()
{
    NVIC_DisableIRQ(TIM6_IRQn);
    TIM6->CR1 = 0;
    RCC->APB1ENR &= ~RCC_APB1ENR_TIM6EN;
}

keyboard_t kbd_getKeys()
{
    keyboard_t keys = 0;

    int16_t left = dialCount[0];
    if (left > lastCount[0])
        keys |= KEY_UP;
    else if (left < lastCount[0])
        keys |= KEY_DOWN;
    lastCount[0] = left;

    int16_t right = dialCount[1];
    if (right > lastCount[1])
        keys |= KNOB_RIGHT;
    else if (right < lastCount[1])
        keys |= KNOB_LEFT;
    lastCount[1] = right;

    if (gpio_readPin(TOUCH_PIRQ) == 0) {
        uint16_t x = touchConvert(0xD0);

        if (x < 2048)
            keys |= KEY_ENTER;
        else
            keys |= KEY_ESC;
    }

    return keys;
}
