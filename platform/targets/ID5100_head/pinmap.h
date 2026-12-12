/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PINMAP_H
#define PINMAP_H

/*
 * Icom ID-5100 head pin map (WIP).
 *
 * The display driver reaches the FSMC through fixed addresses (see hwconfig.h)
 * and the panel reset through PA7 directly, so it does not depend on an
 * stm32-style GPIO struct pinmap. These defines are documentation of the head
 * wiring for the rest of the bring-up (keyboard, links, backlight) and will be
 * fleshed out once the STM32F1xx GPIO/miosix layer lands.
 *
 * Known so far (from the RE):
 *   PA7           LCD reset (active low)
 *   FSMC A16      LCD RS / command-data select
 *   USART3        MAIN-unit link (to the body)
 *   USART2        GPS
 *
 * TODO(id5100-head): keyboard matrix / rotary encoders, backlight pin,
 * PTT/volume, exact FSMC AF pin list.
 */

#define LCD_RST_GPIO_PORT  GPIOA
#define LCD_RST_GPIO_PIN   7

#endif /* PINMAP_H */
