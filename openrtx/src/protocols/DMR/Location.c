/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Location.h"
#include <errno.h>
#include <string.h>

#define BYTE_BITS 8

/*
 * LRRP, as SDRTrunk decodes it: a type octet, a length octet counting the
 * tokens after it, then tokens of one ID octet and a payload whose length the
 * ID fixes, or that a length octet gives for the request ID.
 */
#define LRRP_HEADER 2
#define TOKEN_REQUEST_ID 0x22
#define TOKEN_UNKNOWN_23 0x23
#define TOKEN_TIMESTAMP 0x34
#define TOKEN_VERSION 0x36
#define TOKEN_RESULT 0x37
#define TOKEN_SUCCESS 0x38
#define TOKEN_CIRCLE_2D 0x51
#define TOKEN_CIRCLE_3D 0x55
#define TOKEN_HEADING 0x56
#define TOKEN_POINT_2D 0x66
#define TOKEN_POINT_3D 0x69
#define TOKEN_SPEED 0x6C
#define REQUEST_ID_MAX 4
#define RESULT_LONG 0x80
#define RESULT_CODE_MASK 0x7F
#define RESULT_LONG_MASK 0x7FFF
#define LRRP_RESPONSE_MAX 40

/* Field sizes of the position tokens. */
#define POINT_2D_LENGTH 8
#define RADIUS_LENGTH 2
#define ALTITUDE_LENGTH 3
#define CIRCLE_3D_LENGTH 15
#define TIMESTAMP_LENGTH 5
#define HEADING_STEP 2

/* Latitude: a south flag and a 31-bit magnitude; longitude two's complement. */
#define LAT_SOUTH 0x80000000UL
#define LAT_MAGNITUDE 0x7FFFFFFFUL
#define FULL_TURN_UDEG 360000000LL
#define HALF_TURN_UDEG 180000000LL
#define TWO_POW_32 4294967296LL

/* Timestamp bit fields: year 14, month 4, day 5, hour 5, minute 6, second 6. */
#define TS_YEAR_BITS 14
#define TS_MONTH_BITS 4
#define TS_DAY_BITS 5
#define TS_HOUR_BITS 5
#define TS_MINUTE_BITS 6
#define TS_SECOND_BITS 6

/* LRRP speed is in hundredths, which SDRTrunk reads as km/h. */
#define LRRP_SPEED_PER_TENTH 10

/*
 * LIP short location report, ETSI TS 100 392-18-1 clause 6.2.1: PDU type 2
 * bits, time elapsed 2, longitude 25, latitude 24, position error 3,
 * horizontal velocity 7, direction of travel 4, type of additional data 1,
 * additional data 8.
 */
#define LIP_PDU_TYPE_BITS 2
#define LIP_SHORT_REPORT 0
#define LIP_TIME_BITS 2
#define LIP_LON_BITS 25
#define LIP_LAT_BITS 24
#define LIP_ERROR_BITS 3
#define LIP_SPEED_BITS 7
#define LIP_DIRECTION_BITS 4
#define LIP_ADDITIONAL_BITS 9
#define LIP_TIME_UNKNOWN 3

/*
 * LIP horizontal velocity: km/h up to 28, then 16 * 1.038^(v - 13) km/h, 127
 * unknown. In tenths of km/h, step by step, 1.038 as 1038 / 1000.
 */
#define LIP_SPEED_LINEAR 28
#define LIP_SPEED_UNKNOWN 127
#define LIP_SPEED_MAX_CODE 126
#define LIP_SPEED_BASE 160 // 16 km/h, in tenths
#define LIP_SPEED_OFFSET 13
#define LIP_SPEED_NUM 1038
#define LIP_SPEED_DEN 1000
#define LIP_SPEED_SCALE 1000 // Extra precision while stepping
#define TENTHS 10

/* LIP direction of travel: sixteen sectors of 22.5 degrees. */
#define LIP_DIRECTIONS 16
#define DEGREES_TURN 360

/**
 * Bits being read from or written to an octet string, most significant
 * first.
 */
struct bitCursor {
    uint8_t *data;       ///< For writing.
    const uint8_t *read; ///< For reading.
    size_t pos;          ///< Next bit.
};

static uint32_t getBits(struct bitCursor *c, const size_t count)
{
    uint32_t value = 0;

    for (size_t i = 0; i < count; i++, c->pos++) {
        uint8_t bit = (c->read[c->pos / BYTE_BITS] >> (7 - c->pos % BYTE_BITS))
                    & 1;
        value = (value << 1) | bit;
    }

    return value;
}

static void putBits(struct bitCursor *c, const uint32_t value,
                    const size_t count)
{
    for (size_t i = count; i > 0; i--, c->pos++) {
        uint8_t mask = 0x80 >> (c->pos % BYTE_BITS);

        if ((value >> (i - 1)) & 1)
            c->data[c->pos / BYTE_BITS] |= mask;
    }
}

static int32_t signExtend(const uint32_t value, const size_t bits)
{
    uint32_t sign = 1UL << (bits - 1);

    return (int32_t)((value ^ sign) - sign);
}

/* Scale between a fraction of a turn and millionths of a degree, rounded. */
static int32_t toMicro(const int64_t steps, const int64_t span,
                       const int64_t total)
{
    int64_t num = steps * span;

    return (num + ((num >= 0) ? total / 2 : -total / 2)) / total;
}

static int64_t fromMicro(const int32_t udeg, const int64_t span,
                         const int64_t total)
{
    int64_t num = (int64_t)udeg * total;

    return (num + ((num >= 0) ? span / 2 : -span / 2)) / span;
}

static uint32_t getBe(const uint8_t *data, const size_t length)
{
    uint32_t value = 0;

    for (size_t i = 0; i < length; i++)
        value = (value << BYTE_BITS) | data[i];

    return value;
}

static void putBe(uint8_t *data, uint32_t value, const size_t length)
{
    for (size_t i = length; i > 0; i--) {
        data[i - 1] = value & 0xFF;
        value >>= BYTE_BITS;
    }
}

static void readPoint(const uint8_t *data, struct dmrLocation *loc)
{
    uint32_t lat = getBe(data, 4);
    int32_t lon = (int32_t)getBe(&data[4], 4);
    int32_t magnitude = toMicro(lat & LAT_MAGNITUDE, HALF_TURN_UDEG,
                                TWO_POW_32);

    loc->latitude = (lat & LAT_SOUTH) ? -magnitude : magnitude;
    loc->longitude = toMicro(lon, FULL_TURN_UDEG, TWO_POW_32);
    loc->hasPosition = 1;
}

static void writePoint(uint8_t *data, const struct dmrLocation *loc)
{
    int32_t lat = loc->latitude;
    uint32_t south = (lat < 0) ? LAT_SOUTH : 0;
    int64_t magnitude = fromMicro((lat < 0) ? -lat : lat, HALF_TURN_UDEG,
                                  TWO_POW_32);

    if (magnitude > (int64_t)LAT_MAGNITUDE)
        magnitude = LAT_MAGNITUDE;

    putBe(data, south | (uint32_t)magnitude, 4);
    putBe(&data[4],
          (uint32_t)fromMicro(loc->longitude, FULL_TURN_UDEG, TWO_POW_32), 4);
}

static void readTimestamp(const uint8_t *data, struct dmrLocation *loc)
{
    struct bitCursor c = { .read = data };

    loc->year = getBits(&c, TS_YEAR_BITS);
    loc->month = getBits(&c, TS_MONTH_BITS);
    loc->day = getBits(&c, TS_DAY_BITS);
    loc->hour = getBits(&c, TS_HOUR_BITS);
    loc->minute = getBits(&c, TS_MINUTE_BITS);
    loc->second = getBits(&c, TS_SECOND_BITS);
    loc->hasTime = 1;
}

static void writeTimestamp(uint8_t *data, const struct dmrLocation *loc)
{
    struct bitCursor c = { .data = data };

    memset(data, 0, TIMESTAMP_LENGTH);
    putBits(&c, loc->year, TS_YEAR_BITS);
    putBits(&c, loc->month, TS_MONTH_BITS);
    putBits(&c, loc->day, TS_DAY_BITS);
    putBits(&c, loc->hour, TS_HOUR_BITS);
    putBits(&c, loc->minute, TS_MINUTE_BITS);
    putBits(&c, loc->second, TS_SECOND_BITS);
}

/* Payload length of a response token, or -1 for one not known. */
static int tokenLength(const uint8_t id, const uint8_t *next, size_t left)
{
    switch (id) {
        case TOKEN_SUCCESS:
            return 0;

        case TOKEN_UNKNOWN_23:
        case TOKEN_VERSION:
        case TOKEN_HEADING:
            return 1;

        case TOKEN_SPEED:
            return 2;

        case TOKEN_RESULT:
            return ((left > 0) && (next[0] & RESULT_LONG)) ? 2 : 1;

        case TOKEN_TIMESTAMP:
            return TIMESTAMP_LENGTH;

        case TOKEN_POINT_2D:
            return POINT_2D_LENGTH;

        case TOKEN_CIRCLE_2D:
            return POINT_2D_LENGTH + RADIUS_LENGTH;

        case TOKEN_POINT_3D:
            return POINT_2D_LENGTH + ALTITUDE_LENGTH;

        case TOKEN_CIRCLE_3D:
            return CIRCLE_3D_LENGTH;

        case TOKEN_REQUEST_ID:
            return (left > 0) ? next[0] + 1 : -1;

        default:
            return -1;
    }
}

static void readToken(const uint8_t id, const uint8_t *p,
                      struct dmrLocation *loc)
{
    switch (id) {
        case TOKEN_REQUEST_ID:
            if ((p[0] >= 1) && (p[0] <= REQUEST_ID_MAX)) {
                loc->requestId = getBe(&p[1], p[0]);
                loc->requestIdLength = p[0];
                loc->hasRequest = 1;
            }
            break;

        case TOKEN_RESULT:
            if (p[0] & RESULT_LONG)
                loc->result = getBe(p, 2) & RESULT_LONG_MASK;
            else
                loc->result = p[0] & RESULT_CODE_MASK;
            break;

        case TOKEN_TIMESTAMP:
            readTimestamp(p, loc);
            break;

        case TOKEN_POINT_2D:
            readPoint(p, loc);
            break;

        case TOKEN_CIRCLE_2D:
        case TOKEN_CIRCLE_3D:
            readPoint(p, loc);
            loc->radius = getBe(&p[POINT_2D_LENGTH], RADIUS_LENGTH);
            loc->hasRadius = 1;
            break;

        case TOKEN_POINT_3D:
            readPoint(p, loc);
            loc->altitude = getBe(&p[POINT_2D_LENGTH], ALTITUDE_LENGTH);
            loc->hasAltitude = 1;
            break;

        case TOKEN_HEADING:
            loc->heading = p[0] * HEADING_STEP;
            break;

        case TOKEN_SPEED:
            loc->speed = getBe(p, 2) / LRRP_SPEED_PER_TENTH;
            break;

        default:
            break;
    }
}

static bool isRequest(const uint8_t type)
{
    return (type == DMR_LRRP_IMMEDIATE_REQUEST)
        || (type == DMR_LRRP_TRIGGERED_START)
        || (type == DMR_LRRP_TRIGGERED_STOP);
}

int dmrLrrp_parse(const uint8_t *data, const size_t length,
                  struct dmrLocation *location)
{
    struct dmrLocation loc;
    size_t end;
    size_t pos = LRRP_HEADER;

    if (length < LRRP_HEADER)
        return -EPROTO;

    end = LRRP_HEADER + data[1];
    if (end > length)
        return -EPROTO;

    memset(&loc, 0, sizeof(loc));
    loc.type = data[0];
    loc.speed = DMR_LOCATION_UNKNOWN;
    loc.heading = DMR_LOCATION_UNKNOWN;

    /*
     * Request tokens reuse response IDs with other lengths; only the request
     * ID, which comes first, matters here.
     */
    while (pos < end) {
        uint8_t id = data[pos++];
        int len = tokenLength(id, &data[pos], end - pos);

        if ((len < 0) || ((pos + len) > end))
            break;

        readToken(id, &data[pos], &loc);
        pos += len;

        if (isRequest(loc.type))
            break;
    }

    *location = loc;

    return loc.hasPosition ? 0 : -ENODATA;
}

int dmrLrrp_buildResponse(const struct dmrLocation *location, uint8_t *out,
                          const size_t size)
{
    uint8_t buf[LRRP_RESPONSE_MAX];
    size_t pos = LRRP_HEADER;
    size_t idLength = location->requestIdLength;

    if ((idLength < 1) || (idLength > REQUEST_ID_MAX))
        idLength = REQUEST_ID_MAX;

    buf[0] = DMR_LRRP_IMMEDIATE_RESPONSE;
    if (location->hasRequest) {
        buf[pos++] = TOKEN_REQUEST_ID;
        buf[pos++] = idLength;
        putBe(&buf[pos], location->requestId, idLength);
        pos += idLength;
    }

    if (location->hasTime) {
        buf[pos++] = TOKEN_TIMESTAMP;
        writeTimestamp(&buf[pos], location);
        pos += TIMESTAMP_LENGTH;
    }

    buf[pos++] = location->hasAltitude ? TOKEN_POINT_3D : TOKEN_POINT_2D;
    writePoint(&buf[pos], location);
    pos += POINT_2D_LENGTH;
    if (location->hasAltitude) {
        putBe(&buf[pos], location->altitude, ALTITUDE_LENGTH);
        pos += ALTITUDE_LENGTH;
    }

    if (location->speed != DMR_LOCATION_UNKNOWN) {
        buf[pos++] = TOKEN_SPEED;
        putBe(&buf[pos], location->speed * LRRP_SPEED_PER_TENTH, 2);
        pos += 2;
    }

    if (location->heading != DMR_LOCATION_UNKNOWN) {
        buf[pos++] = TOKEN_HEADING;
        buf[pos++] = (location->heading % DEGREES_TURN) / HEADING_STEP;
    }

    if (pos > size)
        return -EMSGSIZE;

    buf[1] = pos - LRRP_HEADER;
    memcpy(out, buf, pos);

    return pos;
}

/* Step a LIP speed, in thousandths of a tenth of km/h, to the next code. */
static uint64_t lipStep(const uint64_t v)
{
    return (v * LIP_SPEED_NUM + LIP_SPEED_DEN / 2) / LIP_SPEED_DEN;
}

static uint16_t lipRound(const uint64_t v)
{
    return (v + LIP_SPEED_SCALE / 2) / LIP_SPEED_SCALE;
}

static uint16_t lipDecodeSpeed(const uint8_t code)
{
    uint64_t v = (uint64_t)LIP_SPEED_BASE * LIP_SPEED_SCALE;

    if (code == LIP_SPEED_UNKNOWN)
        return DMR_LOCATION_UNKNOWN;

    if (code <= LIP_SPEED_LINEAR)
        return code * TENTHS;

    for (uint8_t k = LIP_SPEED_OFFSET; k < code; k++)
        v = lipStep(v);

    return lipRound(v);
}

/* The code whose speed is nearest. */
static uint8_t lipEncodeSpeed(const uint16_t speed)
{
    uint64_t v = (uint64_t)LIP_SPEED_BASE * LIP_SPEED_SCALE;
    uint16_t prev = LIP_SPEED_LINEAR * TENTHS;

    if (speed == DMR_LOCATION_UNKNOWN)
        return LIP_SPEED_UNKNOWN;

    if (speed < (LIP_SPEED_LINEAR * TENTHS + TENTHS / 2))
        return (speed + TENTHS / 2) / TENTHS;

    for (uint8_t k = LIP_SPEED_OFFSET; k < LIP_SPEED_LINEAR + 1; k++)
        v = lipStep(v);

    for (uint8_t code = LIP_SPEED_LINEAR + 1; code <= LIP_SPEED_MAX_CODE;
         code++) {
        uint16_t here = lipRound(v);

        if (here >= speed)
            return ((here - speed) < (speed - prev)) ? code : code - 1;

        prev = here;
        v = lipStep(v);
    }

    return LIP_SPEED_MAX_CODE;
}

int dmrLip_parse(const uint8_t *data, const size_t length,
                 struct dmrLocation *location)
{
    struct bitCursor c = { .read = data };
    struct dmrLocation loc;
    uint32_t lon;
    uint32_t lat;

    if (length < DMR_LIP_SHORT_LENGTH)
        return -EPROTO;

    if (getBits(&c, LIP_PDU_TYPE_BITS) != LIP_SHORT_REPORT)
        return -ENOTSUP;

    memset(&loc, 0, sizeof(loc));
    getBits(&c, LIP_TIME_BITS);
    lon = getBits(&c, LIP_LON_BITS);
    lat = getBits(&c, LIP_LAT_BITS);
    loc.longitude = toMicro(signExtend(lon, LIP_LON_BITS), FULL_TURN_UDEG,
                            1LL << LIP_LON_BITS);
    loc.latitude = toMicro(signExtend(lat, LIP_LAT_BITS), HALF_TURN_UDEG,
                           1LL << LIP_LAT_BITS);
    loc.error = getBits(&c, LIP_ERROR_BITS);
    loc.speed = lipDecodeSpeed(getBits(&c, LIP_SPEED_BITS));
    loc.heading = getBits(&c, LIP_DIRECTION_BITS) * DEGREES_TURN
                / LIP_DIRECTIONS;
    loc.hasPosition = 1;
    *location = loc;

    return 0;
}

int dmrLip_build(const struct dmrLocation *location, uint8_t *out,
                 const size_t size)
{
    struct bitCursor c = { .data = out };
    int64_t lon = fromMicro(location->longitude, FULL_TURN_UDEG,
                            1LL << LIP_LON_BITS);
    int64_t lat = fromMicro(location->latitude, HALF_TURN_UDEG,
                            1LL << LIP_LAT_BITS);
    uint32_t direction = 0;

    if (size < DMR_LIP_SHORT_LENGTH)
        return -EMSGSIZE;

    /* +180 degrees wraps to -180; +90 does not fit and is clamped. */
    if (lat >= (1LL << (LIP_LAT_BITS - 1)))
        lat = (1LL << (LIP_LAT_BITS - 1)) - 1;

    if (location->heading != DMR_LOCATION_UNKNOWN) {
        direction = ((location->heading % DEGREES_TURN) * LIP_DIRECTIONS
                     + DEGREES_TURN / 2)
                  / DEGREES_TURN;
        direction %= LIP_DIRECTIONS;
    }

    memset(out, 0, DMR_LIP_SHORT_LENGTH);
    putBits(&c, LIP_SHORT_REPORT, LIP_PDU_TYPE_BITS);
    putBits(&c, LIP_TIME_UNKNOWN, LIP_TIME_BITS);
    putBits(&c, (uint32_t)lon, LIP_LON_BITS);
    putBits(&c, (uint32_t)lat, LIP_LAT_BITS);
    putBits(&c, location->error, LIP_ERROR_BITS);
    putBits(&c, lipEncodeSpeed(location->speed), LIP_SPEED_BITS);
    putBits(&c, direction, LIP_DIRECTION_BITS);
    putBits(&c, 0, LIP_ADDITIONAL_BITS);

    return DMR_LIP_SHORT_LENGTH;
}
