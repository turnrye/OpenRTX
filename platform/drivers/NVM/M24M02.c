/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ST M24M02 I2C EEPROM, see M24M02.h.
 */

#include <errno.h>
#include "M24M02.h"

/*
 * Acknowledge polls before a write cycle (10 ms at most) is given up: each
 * poll is a start and nine clocks, at least 20 us on any of our buses.
 */
#define ACK_POLLS 1000

/** Address the device for addr and send the two address bytes. */
static bool devSelect(const struct m24m02Bus *bus, uint32_t addr)
{
    uint8_t dev = (uint8_t)(0xA0 | ((addr >> 15) & 0x06));
    bool ack = false;

    /* The device does not acknowledge while a write cycle runs */
    for (int i = 0; (i < ACK_POLLS) && (ack == false); i++) {
        bus->start(bus->ctx);
        ack = bus->write(bus->ctx, dev);
    }

    if (ack && bus->write(bus->ctx, (uint8_t)(addr >> 8))
        && bus->write(bus->ctx, (uint8_t)addr))
        return true;

    bus->stop(bus->ctx);
    return false;
}

bool m24m02_writable(const struct m24m02Bus *bus, uint32_t addr, size_t n)
{
    if ((addr >= M24M02_SIZE) || (n > M24M02_SIZE - addr))
        return false;

    /* No byte of [addr, addr + n) inside the protected range, if any */
    return (bus->protEnd <= bus->protStart) || (n == 0)
        || (addr + n <= bus->protStart) || (addr >= bus->protEnd);
}

int m24m02_read(const struct m24m02Bus *bus, uint32_t addr, uint8_t *buf,
                size_t n)
{
    if ((addr >= M24M02_SIZE) || (n > M24M02_SIZE - addr))
        return -EINVAL;

    while (n > 0) {
        size_t len = 0x10000u - (addr & 0xFFFFu);
        if (len > n)
            len = n;

        if (devSelect(bus, addr) == false)
            return -EIO;

        bus->start(bus->ctx);
        uint8_t dev = (uint8_t)(0xA1 | ((addr >> 15) & 0x06));
        if (bus->write(bus->ctx, dev) == false) {
            bus->stop(bus->ctx);
            return -EIO;
        }

        for (size_t i = 0; i < len; i++)
            buf[i] = bus->read(bus->ctx, (i + 1) < len);

        bus->stop(bus->ctx);
        addr += len;
        buf += len;
        n -= len;
    }

    return 0;
}

int m24m02_write(const struct m24m02Bus *bus, uint32_t addr, const uint8_t *buf,
                 size_t n)
{
    if (m24m02_writable(bus, addr, n) == false)
        return -EPERM;

    uint32_t last = addr;

    while (n > 0) {
        size_t len = M24M02_PAGE - (addr % M24M02_PAGE);
        if (len > n)
            len = n;

        if (devSelect(bus, addr) == false)
            return -EIO;

        for (size_t i = 0; i < len; i++) {
            if (bus->write(bus->ctx, buf[i]) == false) {
                bus->stop(bus->ctx);
                return -EIO;
            }
        }

        bus->stop(bus->ctx);
        last = addr;
        addr += len;
        buf += len;
        n -= len;
    }

    /* Let the last write cycle finish before the bus is handed on */
    if (devSelect(bus, last) == false)
        return -EIO;

    bus->stop(bus->ctx);
    return 0;
}
