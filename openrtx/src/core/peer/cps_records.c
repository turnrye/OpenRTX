/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "cps_records.h"
#include <string.h>

static void put32(uint8_t *p, const uint32_t v)
{
    cpsRecord_put16(p, (uint16_t)v);
    cpsRecord_put16(p + 2, (uint16_t)(v >> 16));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)cpsRecord_get16(p)
         | ((uint32_t)cpsRecord_get16(p + 2) << 16);
}

void cpsRecord_put16(uint8_t *p, const uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

uint16_t cpsRecord_get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

/*
 * The mode information is one 5-byte union; its M17 view covers every byte
 * of it, so the FM and DMR views travel through it unchanged.
 */
void cpsRecord_packChannel(const channel_t *c, uint8_t *b)
{
    b[0] = c->mode;
    b[1] = (uint8_t)(c->bandwidth | (c->rx_only << 2) | (c->m17_can << 3)
                     | (c->_unused << 7));
    put32(&b[2], c->power);
    put32(&b[6], c->rx_frequency);
    put32(&b[10], c->tx_frequency);
    b[14] = c->scanList_index;
    b[15] = c->groupList_index;
    memcpy(&b[16], c->name, CPS_STR_SIZE);
    memcpy(&b[48], c->descr, CPS_STR_SIZE);
    b[80] = (uint8_t)c->ch_location.ch_lat_int;
    cpsRecord_put16(&b[81], c->ch_location.ch_lat_dec);
    cpsRecord_put16(&b[83], (uint16_t)c->ch_location.ch_lon_int);
    cpsRecord_put16(&b[85], c->ch_location.ch_lon_dec);
    cpsRecord_put16(&b[87], c->ch_location.ch_altitude);
    b[89] = c->m17._unused;
    b[90] = (uint8_t)(c->m17.mode | (c->m17.encr << 4));
    b[91] = c->m17.gps_mode;
    cpsRecord_put16(&b[92], c->m17.contact_index);
    memcpy(&b[94], c->m17_dest, sizeof(c->m17_dest));
    memcpy(&b[104], c->M17_meta_text, sizeof(c->M17_meta_text));
    b[157] = c->sqlLevel;
}

void cpsRecord_unpackChannel(const uint8_t *b, channel_t *c)
{
    c->mode = b[0];
    c->bandwidth = b[1] & 0x03;
    c->rx_only = (b[1] >> 2) & 0x01;
    c->m17_can = (b[1] >> 3) & 0x0F;
    c->_unused = b[1] >> 7;
    c->power = get32(&b[2]);
    c->rx_frequency = get32(&b[6]);
    c->tx_frequency = get32(&b[10]);
    c->scanList_index = b[14];
    c->groupList_index = b[15];
    memcpy(c->name, &b[16], CPS_STR_SIZE);
    memcpy(c->descr, &b[48], CPS_STR_SIZE);
    c->ch_location.ch_lat_int = (int8_t)b[80];
    c->ch_location.ch_lat_dec = cpsRecord_get16(&b[81]);
    c->ch_location.ch_lon_int = (int16_t)cpsRecord_get16(&b[83]);
    c->ch_location.ch_lon_dec = cpsRecord_get16(&b[85]);
    c->ch_location.ch_altitude = cpsRecord_get16(&b[87]);
    c->m17._unused = b[89];
    c->m17.mode = b[90] & 0x0F;
    c->m17.encr = b[90] >> 4;
    c->m17.gps_mode = b[91];
    c->m17.contact_index = cpsRecord_get16(&b[92]);
    memcpy(c->m17_dest, &b[94], sizeof(c->m17_dest));
    memcpy(c->M17_meta_text, &b[104], sizeof(c->M17_meta_text));
    c->sqlLevel = b[157];
}

/* The contact information goes through its M17 view, all six bytes */
void cpsRecord_packContact(const contact_t *c, uint8_t *b)
{
    memcpy(&b[0], c->name, CPS_STR_SIZE);
    b[32] = c->mode;
    memcpy(&b[33], c->info.m17.address, 6);
}

void cpsRecord_unpackContact(const uint8_t *b, contact_t *c)
{
    memcpy(c->name, &b[0], CPS_STR_SIZE);
    c->mode = b[32];
    memcpy(c->info.m17.address, &b[33], 6);
}
