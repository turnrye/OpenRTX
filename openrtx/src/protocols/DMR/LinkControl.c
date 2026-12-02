/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/LinkControl.h"
#include "core/utils.h"
#include <errno.h>
#include <string.h>

/*
 * Layout of a full link control, ETSI TS 102 361-1 clause 7.1, figure 7.1
 * (page 62): octet 0 holds the protect flag, a reserved bit and the opcode,
 * octet 1 the feature set ID, octets 2 to 8 the data.
 */
#define DMR_LC_PF 0x80        // Protect flag, octet 0 bit 7
#define DMR_FID_STANDARD 0x00 // Standard feature set, SFID

/*
 * GPS Info, ETSI TS 102 361-2 clause 7.1.1.3, table 7.3 (page 74): octet 2
 * holds four reserved bits, the 3-bit position error and the top bit of the
 * 25-bit longitude; octets 3 to 5 the rest of the longitude; octets 6 to 8
 * the 24-bit latitude.
 */
#define DMR_GPS_ERROR_SHIFT 1
#define DMR_GPS_ERROR_MASK 0x07
#define DMR_GPS_LON_MSB 0x01
#define DMR_GPS_LON_BITS 25
#define DMR_GPS_LAT_BITS 24

/*
 * Both coordinates step by the same angle: 360 / 2^25 degrees for longitude,
 * clause 7.2.16 (page 83), and 180 / 2^24 degrees for latitude, clause 7.2.17
 * (page 84). In millionths of a degree that is 180e6 / 2^24.
 */
#define DMR_GPS_SPAN_UDEG 180000000LL
#define DMR_GPS_STEPS (1LL << DMR_GPS_LAT_BITS)

/*
 * Talker alias header, ETSI TS 102 361-2 clause 7.1.1.4, table 7.4 (page 74):
 * octet 2 holds the 2-bit format, the 5-bit length and the first of the 49
 * data bits; octets 3 to 8 the other 48.
 */
#define DMR_TA_FORMAT_SHIFT 6
#define DMR_TA_FORMAT_MASK 0x03
#define DMR_TA_LENGTH_SHIFT 1
#define DMR_TA_LENGTH_MASK 0x1F
#define DMR_TA_HEADER_MSB 0x01

void dmr_buildVoiceLc(uint8_t *lc, const bool groupCall, const uint32_t dstId,
                      const uint32_t srcId)
{
    lc[0] = groupCall ? DMR_FLCO_GROUP : DMR_FLCO_PRIVATE;
    lc[1] = 0x00; // Feature set ID, standard
    lc[2] = 0x00; // Service options, none

    lc[3] = (dstId >> 16) & 0xFF;
    lc[4] = (dstId >> 8) & 0xFF;
    lc[5] = dstId & 0xFF;

    lc[6] = (srcId >> 16) & 0xFF;
    lc[7] = (srcId >> 8) & 0xFF;
    lc[8] = srcId & 0xFF;

    lc[9] = 0x00; // The chip fills in the error correction
    lc[10] = 0x00;
    lc[11] = 0x00;
}

void dmr_buildWakeupCsbk(uint8_t *csbk, const uint32_t srcId)
{
    csbk[0] = 0x80 | DMR_CSBKO_BS_DWN_ACT; // Last block
    csbk[1] = 0x00;                        // Feature set ID, standard
    csbk[2] = 0x00;                        // Reserved
    csbk[3] = 0x00;

    csbk[4] = 0xFF; // Repeater address, all
    csbk[5] = 0xFF;
    csbk[6] = 0xFF;

    csbk[7] = (srcId >> 16) & 0xFF;
    csbk[8] = (srcId >> 8) & 0xFF;
    csbk[9] = srcId & 0xFF;
}

/* Service options bit marking an encrypted call. */
#define DMR_SO_PRIVACY 0x40

bool dmr_parseVoiceLc(const uint8_t *lc, struct dmrVoiceCall *call)
{
    uint8_t flco = dmr_lcOpcode(lc);
    if ((flco != DMR_FLCO_GROUP) && (flco != DMR_FLCO_PRIVATE))
        return false;

    call->groupCall = (flco == DMR_FLCO_GROUP);
    call->encrypted = (lc[2] & DMR_SO_PRIVACY) != 0;
    call->dstId = (lc[3] << 16) | (lc[4] << 8) | lc[5];
    call->srcId = (lc[6] << 16) | (lc[7] << 8) | lc[8];

    return true;
}

/**
 * Check the link control carries one of a range of standard opcodes and can be
 * read: a protect flag is reserved, ETSI TS 102 361-1 clause 9.3.10, table 9.25
 * (page 101), so a link control carrying one is not one this code knows.
 */
static int checkLc(const uint8_t *lc, const uint8_t first, const uint8_t last)
{
    uint8_t flco = dmr_lcOpcode(lc);

    if ((flco < first) || (flco > last) || (lc[1] != DMR_FID_STANDARD))
        return -EINVAL;

    if ((lc[0] & DMR_LC_PF) != 0)
        return -EACCES;

    return 0;
}

/**
 * Sign extend a two's complement field.
 */
static int32_t signExtend(const uint32_t value, const uint8_t bits)
{
    const uint32_t sign = 1UL << (bits - 1);

    return (int32_t)(value ^ sign) - (int32_t)sign;
}

/**
 * Convert a coordinate in steps of 180 / 2^24 degrees to millionths of a
 * degree, rounding half away from zero so both hemispheres round alike.
 */
static int32_t toMicrodegrees(const int32_t steps)
{
    int64_t scaled = (int64_t)steps * DMR_GPS_SPAN_UDEG;

    if (scaled >= 0)
        scaled += DMR_GPS_STEPS / 2;
    else
        scaled -= DMR_GPS_STEPS / 2;

    return (int32_t)(scaled / DMR_GPS_STEPS);
}

int dmr_parseGpsInfoLc(const uint8_t *lc, struct dmrGpsInfo *gps)
{
    int ret = checkLc(lc, DMR_FLCO_GPS_INFO, DMR_FLCO_GPS_INFO);
    if (ret < 0)
        return ret;

    uint32_t lon = ((uint32_t)(lc[2] & DMR_GPS_LON_MSB) << 24)
                 | ((uint32_t)lc[3] << 16) | ((uint32_t)lc[4] << 8) | lc[5];
    uint32_t lat = ((uint32_t)lc[6] << 16) | ((uint32_t)lc[7] << 8) | lc[8];

    gps->error = (lc[2] >> DMR_GPS_ERROR_SHIFT) & DMR_GPS_ERROR_MASK;
    gps->longitude = toMicrodegrees(signExtend(lon, DMR_GPS_LON_BITS));
    gps->latitude = toMicrodegrees(signExtend(lat, DMR_GPS_LAT_BITS));

    return 0;
}

/**
 * Convert a coordinate in millionths of a degree to steps of 180 / 2^24
 * degrees, rounding to the nearest step: each value is the centre of its cell,
 * ETSI TS 102 361-2 clauses 7.2.16 and 7.2.17 notes (pages 83 and 84).
 */
static int32_t toSteps(const int32_t microdegrees)
{
    int64_t scaled = (int64_t)microdegrees * DMR_GPS_STEPS;

    if (scaled >= 0)
        scaled += DMR_GPS_SPAN_UDEG / 2;
    else
        scaled -= DMR_GPS_SPAN_UDEG / 2;

    return (int32_t)(scaled / DMR_GPS_SPAN_UDEG);
}

/**
 * Hold a coordinate in steps within the range of a two's complement field.
 */
static int32_t clampSteps(const int32_t steps, const uint8_t bits)
{
    const int32_t max = (1L << (bits - 1)) - 1;

    if (steps > max)
        return max;
    if (steps < -max - 1)
        return -max - 1;

    return steps;
}

void dmr_buildGpsInfoLc(uint8_t *lc, const struct dmrGpsInfo *gps)
{
    const int32_t half = 1L << (DMR_GPS_LON_BITS - 1);
    int32_t lon = toSteps(gps->longitude);
    int32_t lat = toSteps(gps->latitude);

    // 180 degrees east is the same meridian as 180 west, the field's minimum
    if (lon >= half)
        lon -= 2 * half;

    const uint32_t lonBits = (uint32_t)clampSteps(lon, DMR_GPS_LON_BITS);
    const uint32_t latBits = (uint32_t)clampSteps(lat, DMR_GPS_LAT_BITS);

    memset(lc, 0, DMR_LC_LENGTH);
    lc[0] = DMR_FLCO_GPS_INFO;
    lc[1] = DMR_FID_STANDARD;
    lc[2] = ((gps->error & DMR_GPS_ERROR_MASK) << DMR_GPS_ERROR_SHIFT)
          | ((lonBits >> 24) & DMR_GPS_LON_MSB);
    lc[3] = (lonBits >> 16) & 0xFF;
    lc[4] = (lonBits >> 8) & 0xFF;
    lc[5] = lonBits & 0xFF;
    lc[6] = (latBits >> 16) & 0xFF;
    lc[7] = (latBits >> 8) & 0xFF;
    lc[8] = latBits & 0xFF;
}

/*
 * Upper bounds of the position error classes, in metres, ETSI TS 102 361-2
 * table 7.24 (page 83), each one past the largest error of its class.
 */
static const uint32_t errorBounds[] = {
    [DMR_POS_ERROR_2M] = 2,         // Less than 2 m
    [DMR_POS_ERROR_20M] = 20,       // Less than 20 m
    [DMR_POS_ERROR_200M] = 200,     // Less than 200 m
    [DMR_POS_ERROR_2KM] = 2000,     // Less than 2 km
    [DMR_POS_ERROR_20KM] = 20000,   // Less than 20 km
    [DMR_POS_ERROR_200KM] = 200001, // 200 km or less
};

enum dmrPositionError dmr_positionError(const uint32_t meters)
{
    for (size_t i = 0; i < ARRAY_SIZE(errorBounds); i++) {
        if (meters < errorBounds[i])
            return (enum dmrPositionError)i;
    }

    return DMR_POS_ERROR_OVER;
}

int dmr_parseTalkerAliasLc(const uint8_t *lc, struct dmrTalkerAliasLc *ta)
{
    int ret = checkLc(lc, DMR_FLCO_TA_HEADER, DMR_FLCO_TA_BLOCK3);
    if (ret < 0)
        return ret;

    ta->block = dmr_lcOpcode(lc) - DMR_FLCO_TA_HEADER;
    memcpy(ta->data, &lc[2], DMR_TA_DATA_LENGTH);

    if (ta->block == 0) {
        ta->format = (lc[2] >> DMR_TA_FORMAT_SHIFT) & DMR_TA_FORMAT_MASK;
        ta->length = (lc[2] >> DMR_TA_LENGTH_SHIFT) & DMR_TA_LENGTH_MASK;
        ta->data[0] &= DMR_TA_HEADER_MSB;
    } else {
        ta->format = 0;
        ta->length = 0;
    }

    return 0;
}

void dmr_buildTalkerAliasLc(uint8_t *lc, const struct dmrTalkerAliasLc *ta)
{
    memset(lc, 0, DMR_LC_LENGTH);
    lc[0] = DMR_FLCO_TA_HEADER + ta->block;
    lc[1] = DMR_FID_STANDARD;
    memcpy(&lc[2], ta->data, DMR_TA_DATA_LENGTH);

    if (ta->block == 0) {
        lc[2] = ((ta->format & DMR_TA_FORMAT_MASK) << DMR_TA_FORMAT_SHIFT)
              | ((ta->length & DMR_TA_LENGTH_MASK) << DMR_TA_LENGTH_SHIFT)
              | (ta->data[0] & DMR_TA_HEADER_MSB);
    }
}
