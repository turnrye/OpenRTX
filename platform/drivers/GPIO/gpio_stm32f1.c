/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include "drivers/GPIO/gpio_stm32f1.h"

/* CNF[1:0]:MODE[1:0] nibbles, MODE = 11 (50MHz) for outputs */
enum cfgNibble {
    CFG_ANALOG = 0x0,
    CFG_INPUT = 0x4,
    CFG_INPUT_PULL = 0x8,
    CFG_OUTPUT_PP = 0x3,
    CFG_OUTPUT_OD = 0x7,
    CFG_ALT_PP = 0xB,
    CFG_ALT_OD = 0xF,
};

static void writeCfg(GPIO_TypeDef *p, const uint8_t pin, const uint32_t cfg)
{
    volatile uint32_t *reg = (pin < 8) ? &p->CRL : &p->CRH;
    uint8_t shift = (pin & 0x07) * 4;

    *reg = (*reg & ~(0x0FUL << shift)) | (cfg << shift);
}

void gpio_setMode(const void *port, const uint8_t pin, const uint16_t mode)
{
    GPIO_TypeDef *p = (GPIO_TypeDef *)(port);

    switch (mode & 0xFF) {
        case INPUT_PULL_UP:
            p->BSRR = (1 << pin);
            writeCfg(p, pin, CFG_INPUT_PULL);
            break;

        case INPUT_PULL_DOWN:
            p->BRR = (1 << pin);
            writeCfg(p, pin, CFG_INPUT_PULL);
            break;

        case ANALOG:
            writeCfg(p, pin, CFG_ANALOG);
            break;

        case OUTPUT:
            writeCfg(p, pin, CFG_OUTPUT_PP);
            break;

        case OPEN_DRAIN:
        case OPEN_DRAIN_PU:
            writeCfg(p, pin, CFG_OUTPUT_OD);
            break;

        case ALTERNATE:
            writeCfg(p, pin, CFG_ALT_PP);
            break;

        case ALTERNATE_OD:
        case ALTERNATE_OD_PU:
            writeCfg(p, pin, CFG_ALT_OD);
            break;

        case INPUT:
        default:
            writeCfg(p, pin, CFG_INPUT);
            break;
    }
}

void gpio_setOutputSpeed(const void *port, const uint8_t pin,
                         const enum Speed spd)
{
    GPIO_TypeDef *p = (GPIO_TypeDef *)(port);
    volatile uint32_t *reg = (pin < 8) ? &p->CRL : &p->CRH;
    uint8_t shift = (pin & 0x07) * 4;

    /* MODE = 00 means input: leave it alone */
    if ((*reg & (0x03UL << shift)) == 0)
        return;

    *reg = (*reg & ~(0x03UL << shift)) | ((uint32_t)spd << shift);
}

static int gpioApi_mode(const struct gpioDev *dev, const uint8_t pin,
                        const uint16_t mode)
{
    if (pin > 15)
        return -EINVAL;

    gpio_setMode((void *)dev->priv, pin, mode);
    return 0;
}

static void gpioApi_set(const struct gpioDev *dev, const uint8_t pin)
{
    gpio_setPin((void *)dev->priv, pin);
}

static void gpioApi_clear(const struct gpioDev *dev, const uint8_t pin)
{
    gpio_clearPin((void *)dev->priv, pin);
}

static bool gpioApi_read(const struct gpioDev *dev, const uint8_t pin)
{
    return gpio_readPin(dev->priv, pin) != 0;
}

static const struct gpioApi gpioApi = {
    .mode = gpioApi_mode,
    .set = gpioApi_set,
    .clear = gpioApi_clear,
    .read = gpioApi_read,
};

const struct gpioDev GpioA = { .api = &gpioApi, .priv = GPIOA };
const struct gpioDev GpioB = { .api = &gpioApi, .priv = GPIOB };
const struct gpioDev GpioC = { .api = &gpioApi, .priv = GPIOC };
const struct gpioDev GpioD = { .api = &gpioApi, .priv = GPIOD };
const struct gpioDev GpioE = { .api = &gpioApi, .priv = GPIOE };
