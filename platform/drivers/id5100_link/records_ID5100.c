/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings and codeplug records of the ID-5100 head, see records_ID5100.h.
 */

#include <string.h>
#include "records_ID5100.h"

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)get16(p) | ((uint32_t)get16(p + 2) << 16);
}

/*
 * The mode-specific block is packed through the M17 view of the union, which
 * covers all five bytes; on a little-endian GCC target the FM and DMR views
 * share those bytes and bits, so every mode round-trips.
 */
void rec_packChannel(const channel_t *c, uint8_t *b)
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
    put16(&b[81], c->ch_location.ch_lat_dec);
    put16(&b[83], (uint16_t)c->ch_location.ch_lon_int);
    put16(&b[85], c->ch_location.ch_lon_dec);
    put16(&b[87], c->ch_location.ch_altitude);
    b[89] = c->m17._unused;
    b[90] = (uint8_t)(c->m17.mode | (c->m17.encr << 4));
    b[91] = c->m17.gps_mode;
    put16(&b[92], c->m17.contact_index);
}

void rec_unpackChannel(const uint8_t *b, channel_t *c)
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
    c->ch_location.ch_lat_dec = get16(&b[81]);
    c->ch_location.ch_lon_int = (int16_t)get16(&b[83]);
    c->ch_location.ch_lon_dec = get16(&b[85]);
    c->ch_location.ch_altitude = get16(&b[87]);
    c->m17._unused = b[89];
    c->m17.mode = b[90] & 0x0F;
    c->m17.encr = b[90] >> 4;
    c->m17.gps_mode = b[91];
    c->m17.contact_index = get16(&b[92]);
}

/* The info block goes through the M17 view, which covers all six bytes */
void rec_packContact(const contact_t *c, uint8_t *b)
{
    memcpy(&b[0], c->name, CPS_STR_SIZE);
    b[32] = c->mode;
    memcpy(&b[33], c->info.m17.address, 6);
}

void rec_unpackContact(const uint8_t *b, contact_t *c)
{
    memcpy(c->name, &b[0], CPS_STR_SIZE);
    c->mode = b[32];
    memcpy(c->info.m17.address, &b[33], 6);
}

void rec_packSettings(const struct settings *s, const channel_t *vfo,
                      uint8_t *b)
{
    b[0] = REC_SETTINGS_VERSION;

    uint8_t *p = &b[1];
    p[0] = s->brightness;
    p[1] = s->contrast;
    p[2] = vfo->sqlLevel;
    p[3] = s->voxLevel;
    p[4] = (uint8_t)s->utc_timezone;
    p[5] = s->gps_enabled ? 1 : 0;
    memcpy(&p[6], s->callsign, 10);
    p[16] = (uint8_t)(s->display_timer | (vfo->m17_can << 4));
    p[17] = (uint8_t)(s->vpLevel | (s->vpPhoneticSpell << 3)
                      | (s->macroMenuLatch << 4) | (s->highContrast << 5)
                      | (s->crispText << 6));
    p[18] = s->m17_can_rx ? 1 : 0;
    memcpy(&p[19], vfo->m17_dest, 10);
    p[29] = s->showBatteryIcon ? 1 : 0;
    p[30] = s->gpsSetTime ? 1 : 0;
    memcpy(&p[31], vfo->M17_meta_text, 53);

    rec_packChannel(vfo, &b[1 + REC_SETTINGS_LEN]);
}

bool rec_unpackSettings(const uint8_t *b, size_t n, struct settings *s,
                        channel_t *vfo)
{
    if ((n != REC_BLOB_LEN) || (b[0] != REC_SETTINGS_VERSION))
        return false;

    /* The VFO channel first: the record keeps its CAN, squelch, destination
     * and meta text among the settings */
    rec_unpackChannel(&b[1 + REC_SETTINGS_LEN], vfo);

    const uint8_t *p = &b[1];
    s->brightness = p[0];
    s->contrast = p[1];
    vfo->sqlLevel = p[2];
    s->voxLevel = p[3];
    s->utc_timezone = (int8_t)p[4];
    s->gps_enabled = p[5] != 0;
    memset(s->callsign, 0, sizeof(s->callsign));
    memcpy(s->callsign, &p[6], 9);
    s->display_timer = p[16] & 0x0F;
    vfo->m17_can = p[16] >> 4;
    s->vpLevel = p[17] & 0x07;
    s->vpPhoneticSpell = (p[17] >> 3) & 1;
    s->macroMenuLatch = (p[17] >> 4) & 1;
    s->highContrast = (p[17] >> 5) & 1;
    s->crispText = (p[17] >> 6) & 1;
    s->m17_can_rx = p[18] != 0;
    memcpy(vfo->m17_dest, &p[19], 10);
    vfo->m17_dest[9] = '\0';
    s->showBatteryIcon = p[29] != 0;
    s->gpsSetTime = p[30] != 0;
    memcpy(vfo->M17_meta_text, &p[31], 53);
    vfo->M17_meta_text[52] = '\0';

    return true;
}
