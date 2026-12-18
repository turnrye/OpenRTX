/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/aprs_settings.h"
#include "core/beacon.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

const struct aprsSettings aprsSettings_default = {
    .ssid = 7, // a handheld or a mobile
    .beaconMethod = BEACON_OFF,
    .beaconFixed = 0,
    .beaconCourseSpeed = 1,
    .beaconAltitude = 1,
    ._reserved = 0,
    .beaconInterval = 600,
    .beaconMaxInterval = 1800,
    .beaconErrThreshold = 600,
    .symTable = '/',
    .symCode = '>', // a car
    .path = "WIDE1-1,WIDE2-1",
    .comment = "OpenRTX",
    .fixedLat = 0,
    .fixedLon = 0,
    .frequency = APRS_FREQ_DEFAULT,
    .digiMode = 0,
    .digiDelay = 5,
    .digiHops = 4,
    .digiDirect = 1,
    .digiAlias = "",
};

void aprsSettings_address(const char *callsign, uint8_t ssid, char *out,
                          size_t len)
{
    if (len == 0)
        return;

    if ((ssid == 0) || (ssid > 15))
        snprintf(out, len, "%s", callsign);
    else
        snprintf(out, len, "%s-%u", callsign, (unsigned)ssid);
}

size_t aprsSettings_recordSize(void)
{
    return APRS_SETTINGS_RECORD + sizeof(struct aprsSettings);
}

size_t aprsSettings_encode(const struct aprsSettings *s, uint8_t *out,
                           size_t size)
{
    if (size < aprsSettings_recordSize())
        return 0;

    out[0] = APRS_SETTINGS_VERSION;
    out[1] = (uint8_t)sizeof(struct aprsSettings);
    memcpy(&out[APRS_SETTINGS_RECORD], s, sizeof(struct aprsSettings));
    return aprsSettings_recordSize();
}

/** A string field that lost its terminator ends at its last byte. */
static void terminate(char *s, size_t size)
{
    s[size - 1] = '\0';
}

int aprsSettings_decode(struct aprsSettings *s, const uint8_t *rec, size_t len)
{
    if ((len < APRS_SETTINGS_RECORD) || (rec[0] == 0) || (rec[0] == 0xFF))
        return -EINVAL;

    size_t n = rec[1];
    if ((n == 0) || (n > len - APRS_SETTINGS_RECORD))
        return -EINVAL;
    if (n > sizeof(struct aprsSettings))
        n = sizeof(struct aprsSettings);

    // The fields the record lacks keep their defaults
    struct aprsSettings tmp = aprsSettings_default;
    memcpy(&tmp, &rec[APRS_SETTINGS_RECORD], n);

    if (tmp.ssid > 15)
        tmp.ssid = 0;
    if (tmp.beaconInterval < 30)
        tmp.beaconInterval = 30;
    if (tmp.beaconMaxInterval < tmp.beaconInterval)
        tmp.beaconMaxInterval = tmp.beaconInterval;
    if ((tmp.symTable < 0x21) || (tmp.symTable > 0x7E))
        tmp.symTable = aprsSettings_default.symTable;
    if ((tmp.symCode < 0x21) || (tmp.symCode > 0x7E))
        tmp.symCode = aprsSettings_default.symCode;
    terminate(tmp.path, sizeof(tmp.path));
    terminate(tmp.comment, sizeof(tmp.comment));
    terminate(tmp.digiAlias, sizeof(tmp.digiAlias));
    if (tmp.frequency == 0)
        tmp.frequency = APRS_FREQ_DEFAULT;

    *s = tmp;
    return 0;
}
