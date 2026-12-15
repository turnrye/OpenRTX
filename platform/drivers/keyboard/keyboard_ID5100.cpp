/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdint.h>
#include <stdbool.h>
#include "peripherals/gpio.h"
extern "C" {
#include "interfaces/keyboard.h"
}
#include "hwconfig.h"
#include "rtx_ID5100_proxy.h"
#include "id5100_link.h"
#include "mic_keys.h"

/*
 * Icom ID-5100 head front panel keys.
 *
 * The head has no discrete keys: the front panel is two rotary encoders
 * (Band A/B [DIAL]), four potentiometers (read by platform.c) and the touch
 * panel (touch_ID5100.c, turned into key presses by the UI). The encoders map
 * onto OpenRTX keys as follows:
 *
 *   Band B (right) [DIAL]  -> KNOB_LEFT / KNOB_RIGHT
 *   Band A (left)  [DIAL]  -> KEY_UP / KEY_DOWN, one event per detent
 *
 * Encoders are sampled at 1kHz from TIM6, as the stock firmware does, and
 * decoded as full quadrature; one count is four transitions. Direction and
 * transitions per detent are not verified on hardware yet.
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

void kbd_init()
{
    gpio_setMode(L_DIAL_A, INPUT_PULL_UP);
    gpio_setMode(L_DIAL_B, INPUT_PULL_UP);
    gpio_setMode(R_DIAL_A, INPUT_PULL_UP);
    gpio_setMode(R_DIAL_B, INPUT_PULL_UP);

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

    /* The HM-207's serial decoder rides MIC_KEY frames: nine held-key
     * bits become held keys, so the input layer's long-press and repeat
     * work (UP/DOWN step the VFO like the stock mic). VFO/MR, HOME/CALL
     * and MAIN/DUAL take the device-specific F3..F5 slots until the UI
     * gives them roles of their own. */
    uint16_t mic = rtxProxy_getMicKeysFull();
    keys |= ((mic & (1u << MIC_UP)) ? KEY_UP : 0)
          | ((mic & (1u << MIC_DOWN)) ? KEY_DOWN : 0)
          | ((mic & (1u << MIC_ENT)) ? KEY_ENTER : 0)
          | ((mic & (1u << MIC_CLR)) ? KEY_ESC : 0)
          | ((mic & (1u << MIC_F1)) ? KEY_F1 : 0)
          | ((mic & (1u << MIC_F2)) ? KEY_F2 : 0)
          | ((mic & (1u << MIC_VFOMR)) ? KEY_F3 : 0)
          | ((mic & (1u << MIC_HOMECALL)) ? KEY_F4 : 0)
          | ((mic & (1u << MIC_MAINDUAL)) ? KEY_F5 : 0);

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

    return keys;
}
