/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef M24M02_H
#define M24M02_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * ST M24M02 I2C EEPROM (256 KB, 256-byte pages) over a caller-supplied I2C
 * master. Portable C, no platform dependencies. The device byte carries
 * A17:A16 in bits 2:1, then two address bytes follow.
 *
 * A device may have a protected range, for data that must never be written
 * (a calibration a manufacturer stored there, say): writes touching it are
 * refused before any bus traffic. By default there is none.
 */

#define M24M02_SIZE 0x40000u
#define M24M02_PAGE 256u

/** I2C master primitives, one byte at a time, and the device's settings. */
struct m24m02Bus {
    void (*start)(void *ctx);
    void (*stop)(void *ctx);
    bool (*write)(void *ctx, uint8_t b); ///< true on ACK
    uint8_t (*read)(void *ctx, bool ack);
    void *ctx;
    uint32_t protStart; ///< First byte never written
    uint32_t protEnd;   ///< Past the last one; protEnd <= protStart: none
};

/**
 * Check a write range against the device size and its protected range.
 *
 * @param bus: the device.
 * @param addr: first byte.
 * @param n: length.
 * @return true if the whole range may be written.
 */
bool m24m02_writable(const struct m24m02Bus *bus, uint32_t addr, size_t n);

/**
 * Read bytes, split at the 64 KB device-select boundaries.
 *
 * @param bus: I2C master.
 * @param addr: first byte.
 * @param buf: destination.
 * @param n: length.
 * @return 0 on success, -EINVAL out of range, -EIO if the device did not answer.
 */
int m24m02_read(const struct m24m02Bus *bus, uint32_t addr, uint8_t *buf,
                size_t n);

/**
 * Write bytes, split at page boundaries, waiting out each write cycle by
 * acknowledge polling.
 *
 * @param bus: I2C master.
 * @param addr: first byte.
 * @param buf: data.
 * @param n: length.
 * @return 0 on success, -EPERM on a range m24m02_writable() refuses, -EIO if
 * the device did not answer.
 */
int m24m02_write(const struct m24m02Bus *bus, uint32_t addr, const uint8_t *buf,
                 size_t n);

#ifdef __cplusplus
}
#endif

#endif /* M24M02_H */
