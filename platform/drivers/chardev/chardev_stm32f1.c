/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "chardev_stm32f1.h"
#include "drivers/USART3.h"
#include <errno.h>

static int usartInit(const struct chardev *dev)
{
    const struct chardevStm32f1Cfg *cfg = dev->config;

    usart3_init(cfg->baudrate);
    return 0;
}

static int usartTerminate(const struct chardev *dev)
{
    (void)dev;

    usart3_terminate();
    return 0;
}

static ssize_t usartRead(const struct chardev *dev, void *data,
                         const size_t len)
{
    (void)dev;
    return usart3_readNonBlocking(data, len);
}

static ssize_t usartWrite(const struct chardev *dev, const void *data,
                          const size_t len)
{
    (void)dev;
    return usart3_writeBlock((void *)data, len, 0);
}

static int usartIoctl(const struct chardev *dev, const int cmd, const void *arg)
{
    (void)dev;
    (void)cmd;
    (void)arg;
    return -ENOTSUP;
}

const struct chardev_api chardevStm32f1_api = {
    .init = usartInit,
    .terminate = usartTerminate,
    .read = usartRead,
    .write = usartWrite,
    .ioctl = usartIoctl,
};
