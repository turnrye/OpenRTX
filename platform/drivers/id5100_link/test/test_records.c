/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Host test of the head's settings and codeplug records: on a little-endian
 * GCC host the packed structs are laid out as OpenRTX's binary codeplug, so
 * every record must equal the struct's bytes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "id5100_link.h"
#include "records_ID5100.h"

static int fails;
#define CHECK(c)                                               \
    do {                                                       \
        if (!(c)) {                                            \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); \
            fails++;                                           \
        }                                                      \
    } while (0)

static void fill(void *p, size_t n)
{
    uint8_t *b = p;
    for (size_t i = 0; i < n; i++)
        b[i] = (uint8_t)rand();
}

int main()
{
    CHECK(sizeof(channel_t) == REC_CHANNEL_LEN);
    CHECK(sizeof(channel_t) == LINK_CPS_CHANNEL_LEN);
    CHECK(sizeof(contact_t) == REC_CONTACT_LEN);
    CHECK(sizeof(contact_t) == LINK_CPS_CONTACT_LEN);
    CHECK(sizeof(bankHdr_t) == LINK_CPS_BANK_HDR_LEN);
    CHECK(REC_BLOB_LEN <= LINK_SETTINGS_MAX);

    for (int i = 0; i < 1000; i++) {
        channel_t c, c2;
        uint8_t b[REC_CHANNEL_LEN];
        fill(&c, sizeof(c));
        rec_packChannel(&c, b);
        CHECK(memcmp(b, &c, sizeof(c)) == 0);
        rec_unpackChannel(b, &c2);
        CHECK(memcmp(&c, &c2, sizeof(c)) == 0);

        contact_t t, t2;
        uint8_t tb[REC_CONTACT_LEN];
        fill(&t, sizeof(t));
        rec_packContact(&t, tb);
        CHECK(memcmp(tb, &t, sizeof(t)) == 0);
        rec_unpackContact(tb, &t2);
        CHECK(memcmp(&t, &t2, sizeof(t)) == 0);
    }

    /* Spot checks against the documented offsets */
    channel_t c;
    uint8_t b[REC_CHANNEL_LEN];
    memset(&c, 0, sizeof(c));
    c.mode = OPMODE_FM;
    c.bandwidth = 1;
    c.rx_frequency = 146520000;
    c.fm.rxToneEn = 1;
    c.fm.rxTone = CTCSS_100_0;
    strcpy(c.name, "Simplex");
    rec_packChannel(&c, b);
    CHECK(b[1] == 1 && b[6] == 0xC0 && b[9] == 0x08);
    CHECK(b[89] == (1 | (CTCSS_100_0 << 1))
          && strcmp((char *)&b[16], "Simplex") == 0);

    /* Settings: the record body is settings_t without the reflector */
    settings_t s = default_settings, s2;
    channel_t vfo, vfo2;
    uint8_t blob[REC_BLOB_LEN];
    s.brightness = 37;
    s.utc_timezone = -12;
    s.gps_enabled = true;
    s.vpLevel = 5;
    s.crispText = 1;
    strcpy(s.callsign, "K0RET");
    fill(&vfo, sizeof(vfo));
    rec_packSettings(&s, &vfo, blob);
    CHECK(blob[0] == REC_SETTINGS_VERSION && blob[1] == 37);
    CHECK(memcmp(&blob[1], &s, REC_SETTINGS_LEN) == 0);
    memset(&s2, 0, sizeof(s2));
    CHECK(rec_unpackSettings(blob, sizeof(blob), &s2, &vfo2));
    CHECK(memcmp(&s, &s2, REC_SETTINGS_LEN) == 0);
    CHECK(memcmp(&vfo, &vfo2, sizeof(vfo)) == 0);
    blob[0] = 2;
    CHECK(!rec_unpackSettings(blob, sizeof(blob), &s2, &vfo2));
    CHECK(!rec_unpackSettings(blob, sizeof(blob) - 1, &s2, &vfo2));

    printf(fails ? "FAILED %d\n" : "ALL RECORD TESTS PASS\n", fails);
    return fails != 0;
}
