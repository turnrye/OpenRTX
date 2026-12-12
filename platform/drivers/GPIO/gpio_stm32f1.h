/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef GPIO_STM32F1_H
#define GPIO_STM32F1_H

#include "peripherals/gpio.h"
#include "stm32f1xx.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * GPIO driver for the STM32F1 family.
 *
 * The F1 GPIO block differs from the F2/F4/H7 one: each pin has a 4-bit
 * CNF/MODE field in CRL (pins 0-7) or CRH (pins 8-15), input pull-up versus
 * pull-down is selected through ODR, the output speed is part of the MODE
 * field and alternate functions are not numbered (peripheral remapping goes
 * through AFIO->MAPR). Hence:
 *  - ALTERNATE_FUNC(x) is accepted and ignored;
 *  - OPEN_DRAIN_PU and ALTERNATE_OD_PU behave as plain open drain, the F1 has
 *    no internal pull-up on outputs;
 *  - outputs are configured at 50MHz, use gpio_setOutputSpeed() to slow down.
 */

/**
 * Maximum GPIO output switching speed, values are the MODE field encoding.
 */
enum Speed {
    LOW = 0x2,    ///< 2MHz
    MEDIUM = 0x1, ///< 10MHz
    FAST = 0x3,   ///< 50MHz
    HIGH = 0x3    ///< 50MHz, the F1 maximum
};

/**
 * STM32F1 gpio devices
 */
extern const struct gpioDev GpioA;
extern const struct gpioDev GpioB;
extern const struct gpioDev GpioC;
extern const struct gpioDev GpioD;
extern const struct gpioDev GpioE;

/**
 * Configure gpio pin functional mode.
 *
 * @param port: gpio port.
 * @param pin: gpio pin number, between 0 and 15.
 * @param mode: bit 7:0 set gpio functional mode, bit 15:8 are ignored.
 */
void gpio_setMode(const void *port, const uint8_t pin, const uint16_t mode);

/**
 * Configure gpio pin maximum output speed. Has no effect on input pins.
 *
 * @param port: gpio port.
 * @param pin: gpio pin number, between 0 and 15.
 * @param spd: gpio output speed to be set.
 */
void gpio_setOutputSpeed(const void *port, const uint8_t pin,
                         const enum Speed spd);

/**
 * Set gpio pin to high logic level.
 * NOTE: this operation is performed atomically.
 *
 * @param port: gpio port.
 * @param pin: gpio pin number, between 0 and 15.
 */
static inline void gpio_setPin(const void *port, const uint8_t pin)
{
    ((GPIO_TypeDef *)(port))->BSRR = (1 << pin);
}

/**
 * Set gpio pin to low logic level.
 * NOTE: this operation is performed atomically.
 *
 * @param port: gpio port.
 * @param pin: gpio pin number, between 0 and 15.
 */
static inline void gpio_clearPin(const void *port, const uint8_t pin)
{
    ((GPIO_TypeDef *)(port))->BRR = (1 << pin);
}

/**
 * Read gpio pin's logic level.
 *
 * @param port: gpio port.
 * @param pin: gpio pin number, between 0 and 15.
 * @return 1 if pin is at high logic level, 0 if pin is at low logic level.
 */
static inline uint8_t gpio_readPin(const void *port, const uint8_t pin)
{
    GPIO_TypeDef *p = (GPIO_TypeDef *)(port);
    return ((p->IDR & (1 << pin)) != 0) ? 1 : 0;
}

#ifdef __cplusplus
}
#endif

#endif /* GPIO_STM32F1_H */
