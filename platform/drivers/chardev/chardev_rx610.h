/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CHARDEV_RX610_H
#define CHARDEV_RX610_H

#include "interfaces/chardev.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Configuration of an RX610 SCI as a character device: asynchronous, 8N1.
 */
struct chardevRx610Cfg {
    int ch;       ///< SCI channel
    uint8_t brr;  ///< Bit rate register
    uint8_t semr; ///< Serial extended mode register
};

/**
 * Character device driver of the RX610's SCIs. Reads never wait, writes wait
 * for each byte to leave.
 */
extern const struct chardev_api chardevRx610_api;

#ifdef __cplusplus
}
#endif

#endif // CHARDEV_RX610_H
