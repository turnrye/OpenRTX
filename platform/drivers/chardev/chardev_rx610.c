/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "chardev_rx610.h"
#include "sci_rx610.h"
#include <errno.h>

static int sciInit(const struct chardev *dev)
{
    const struct chardevRx610Cfg *cfg = dev->config;

    sci_init(cfg->ch, cfg->brr, cfg->semr);
    return 0;
}

static int sciTerminate(const struct chardev *dev)
{
    (void)dev;
    return 0;
}

static ssize_t sciRead(const struct chardev *dev, void *data, const size_t len)
{
    const struct chardevRx610Cfg *cfg = dev->config;
    uint8_t *out = data;
    size_t n = 0;

    while (n < len) {
        int c = sci_getc(cfg->ch);
        if (c < 0)
            break;

        out[n++] = (uint8_t)c;
    }

    return (ssize_t)n;
}

static ssize_t sciWrite(const struct chardev *dev, const void *data,
                        const size_t len)
{
    const struct chardevRx610Cfg *cfg = dev->config;
    const uint8_t *in = data;

    for (size_t i = 0; i < len; i++)
        sci_putc(cfg->ch, in[i]);

    return (ssize_t)len;
}

static int sciIoctl(const struct chardev *dev, const int cmd, const void *arg)
{
    (void)dev;
    (void)cmd;
    (void)arg;
    return -ENOTSUP;
}

const struct chardev_api chardevRx610_api = {
    .init = sciInit,
    .terminate = sciTerminate,
    .read = sciRead,
    .write = sciWrite,
    .ioctl = sciIoctl,
};
