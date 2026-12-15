/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CHARDEV_STM32F1_H
#define CHARDEV_STM32F1_H

#include "interfaces/chardev.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Configuration of the STM32F1's USART3 as a character device, 8N1.
 */
struct chardevStm32f1Cfg {
    unsigned int baudrate; ///< Bit rate
};

/**
 * Character device driver of the STM32F1's USART3. Reads never wait, writes
 * wait for each byte to leave.
 */
extern const struct chardev_api chardevStm32f1_api;

#ifdef __cplusplus
}
#endif

#endif // CHARDEV_STM32F1_H
