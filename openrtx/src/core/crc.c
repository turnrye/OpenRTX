/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/crc.h"

uint16_t crc_m17(const void *data, const size_t len)
{
    static const uint16_t CRC_M17_TABLE[] = { 0x0000, 0x5935, 0xb26a, 0xeb5f,
                                              0x3de1, 0x64d4, 0x8f8b, 0xd6be,
                                              0x7bc2, 0x22f7, 0xc9a8, 0x909d,
                                              0x4623, 0x1f16, 0xf449, 0xad7c };
    uint16_t crc = 0xFFFF;
    const uint8_t *d = (const uint8_t *)data;

    for (size_t i = 0; i < len; i++) {
        uint8_t tbl_idx = (crc >> 12) ^ (d[i] >> 4);
        crc = CRC_M17_TABLE[tbl_idx & 0x0f] ^ (crc << 4);
        tbl_idx = (crc >> 12) ^ d[i];
        crc = CRC_M17_TABLE[tbl_idx & 0x0f] ^ (crc << 4);
    }
    return crc;
}

static uint16_t ccitt(uint16_t crc, const void *data, const size_t len)
{
    uint16_t x = 0;
    const uint8_t *buf = ((const uint8_t *)data);

    for (size_t i = 0; i < len; i++) {
        x = (crc >> 8) ^ buf[i];
        x ^= x >> 4;
        crc = (crc << 8) ^ (x << 12) ^ (x << 5) ^ x;
    }

    return crc;
}

uint16_t crc_ccitt(const void *data, const size_t len)
{
    return ccitt(0x0000, data, len);
}

uint16_t crc_augCcitt(const void *data, const size_t len)
{
    return ccitt(0x1D0F, data, len);
}

uint16_t crc_ccittFalse(const void *data, const size_t len)
{
    return ccitt(0xFFFF, data, len);
}

uint8_t crc_oneWire(const uint8_t *data, const size_t len)
{
    uint8_t crc = 0xff;

    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];

        for (uint8_t j = 0; j < 8; j++) {
            if (crc & 0x80)
                crc = (crc << 1) ^ 0x31;
            else
                crc = (crc << 1);
        }
    }
    return crc;
}

uint32_t crc_32(const void *data, const size_t len)
{
    // Four bits at a time, to keep the table small
    static const uint32_t table[16] = {
        0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4,
        0x4DB26158, 0x5005713C, 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C,
        0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C,
    };
    const uint8_t *buf = ((const uint8_t *)data);
    uint32_t crc = 0xFFFFFFFF;

    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];
        crc = (crc >> 4) ^ table[crc & 0x0F];
        crc = (crc >> 4) ^ table[crc & 0x0F];
    }

    return ~crc;
}

uint16_t crc_x25(const void *data, const size_t len)
{
    static const uint16_t POLY_REFLECTED = 0x8408;
    uint16_t crc = 0xFFFF;
    const uint8_t *buf = ((const uint8_t *)data);

    for (size_t i = 0; i < len; i++) {
        crc ^= buf[i];

        for (uint8_t bit = 0; bit < 8; bit++) {
            if ((crc & 0x0001) != 0)
                crc = (crc >> 1) ^ POLY_REFLECTED;
            else
                crc = crc >> 1;
        }
    }

    return (uint16_t)~crc;
}

uint32_t crc_32Msb(uint32_t state, const void *data, const size_t len)
{
    static const uint32_t POLY = 0x04C11DB7;
    static const uint32_t TOP = 0x80000000;
    const uint8_t *buf = (const uint8_t *)data;

    for (size_t i = 0; i < len; i++) {
        state ^= (uint32_t)buf[i] << 24;
        for (uint8_t bit = 0; bit < 8; bit++)
            state = (state & TOP) ? (state << 1) ^ POLY : state << 1;
    }

    return state;
}
