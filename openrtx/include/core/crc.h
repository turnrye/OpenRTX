/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CRC_H
#define CRC_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Compute the M17 16-bit CRC over a given block of data.
 *
 * Created using pycrc https://pycrc.org with the configuration:
 *  - Width         = 16
 *  - Poly          = 0x5935
 *  - XorIn         = 0xffff
 *  - ReflectIn     = False
 *  - XorOut        = 0x0000
 *  - ReflectOut    = False
 *  - Algorithm     = table-driven
 *
 * @param data: input data.
 * @param len: data length, in bytes.
 * @return A uint16_t M17 CRC.
 */
uint16_t crc_m17(const void *data, const size_t len);

/**
 * Compute the CCITT 16-bit CRC over a given block of data.
 *
 * @param data: input data.
 * @param len: data length, in bytes.
 * @return CCITT CRC.
 */
uint16_t crc_ccitt(const void *data, const size_t len);

/**
 * Compute the 8-bit CRC over a given block of data using the Maxim/Dallas
 * 1-Write polynomial.
 *
 * @param data: input data.
 * @param: len data length in bytes
 * @return 8-bit CRC
 */
uint8_t crc_oneWire(const uint8_t *data, const size_t len);

/**
 * Compute the 32-bit CRC of zlib, Ethernet and PNG over a given block of data:
 * polynomial 0x04C11DB7, reflected, initial value and final XOR 0xFFFFFFFF.
 *
 * @param data: input data.
 * @param len: data length, in bytes.
 * @return 32-bit CRC.
 */
uint32_t crc_32(const void *data, const size_t len);

/**
 * Compute the CRC-16/X-25 over a given block of data: polynomial 0x1021
 * processed reflected (0x8408), initial value 0xFFFF, result complemented.
 * This is not crc_ccitt(), which is the unreflected CRC-16/XMODEM. D-STAR
 * protects its radio header with it and sends it low byte first (JARL D-STAR
 * standard 6.0a, 4.1.1k and appendix 2). The check value of "123456789" is
 * 0x906E.
 *
 * @param data: input data.
 * @param len: data length, in bytes.
 * @return X-25 CRC.
 */
uint16_t crc_x25(const void *data, const size_t len);

#ifdef __cplusplus
}
#endif

#endif /* CRC_H */
