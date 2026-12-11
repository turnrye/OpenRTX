/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_LOCATION_H
#define DMR_LOCATION_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Position reports carried over DMR packet data:
 *
 * - ETSI LIP on UDP port 5017, the location protocol ETSI TS 102 361-3
 *   clause 5.7.2 (page 35) requires, defined by TETRA LIP, ETSI TS 100
 *   392-18-1. Only the short location report is read. The layout is that
 *   public standard; the DMR GPS Info link control, which is derived from it,
 *   shares its 25-bit longitude, 24-bit latitude and position error.
 * - Motorola LRRP on UDP port 4001. Motorola publishes nothing; the token
 *   layout comes from the SDRTrunk decoder (module/decode/ip/mototrbo/lrrp)
 *   and rests on open-source behaviour.
 */

/** Unknown speed or heading. */
#define DMR_LOCATION_UNKNOWN 0xFFFF

/**
 * LRRP message types, as SDRTrunk names them.
 */
enum dmrLrrpType {
    DMR_LRRP_IMMEDIATE_REQUEST = 0x05,  ///< Where are you now?
    DMR_LRRP_IMMEDIATE_RESPONSE = 0x07, ///< Here I am.
    DMR_LRRP_TRIGGERED_START = 0x09,    ///< Report periodically.
    DMR_LRRP_TRIGGERED_ANSWER = 0x0B,   ///< Periodic reports started.
    DMR_LRRP_TRIGGERED_REPORT = 0x0D,   ///< A periodic report.
    DMR_LRRP_TRIGGERED_STOP = 0x0F,     ///< Stop reporting.
    DMR_LRRP_STOP_ANSWER = 0x11,        ///< Periodic reports stopped.
};

/**
 * A reported position. Coordinates are in millionths of a degree, as in
 * `core/gps.h` and `struct dmrGpsInfo`.
 */
struct dmrLocation {
    int32_t latitude;        ///< Millionths of a degree, north positive.
    int32_t longitude;       ///< Millionths of a degree, east positive.
    int32_t altitude;        ///< Centimetres, LRRP only.
    uint32_t requestId;      ///< LRRP request this answers.
    uint32_t radius;         ///< Centimetres of uncertainty, LRRP only.
    uint16_t speed;          ///< Tenths of km/h, or DMR_LOCATION_UNKNOWN.
    uint16_t heading;        ///< Degrees from true north, or unknown.
    uint16_t year;           ///< UTC time of the fix, LRRP only.
    uint16_t result;         ///< LRRP result code, 0 for success.
    uint8_t month;           ///< 1 to 12.
    uint8_t day;             ///< 1 to 31.
    uint8_t hour;            ///< 0 to 23.
    uint8_t minute;          ///< 0 to 59.
    uint8_t second;          ///< 0 to 59.
    uint8_t error;           ///< LIP: an enum dmrPositionError.
    uint8_t type;            ///< LRRP: an enum dmrLrrpType.
    uint8_t requestIdLength; ///< Octets of the request ID, 1 to 4.
    // clang-format off: it breaks the alignment of the bitfield
    uint8_t hasPosition : 1, ///< Latitude and longitude are set.
            hasAltitude : 1, ///< Altitude is set.
            hasRadius   : 1, ///< Radius is set.
            hasTime     : 1, ///< Time of the fix is set.
            hasRequest  : 1, ///< Request ID is set.
            _reserved   : 3;
    // clang-format on
};

/**
 * Read an LRRP message: a location response or report, or a request, whose
 * request ID a response must echo.
 *
 * Tokens this side does not know stop the reading, as their length is not
 * known; whatever came before them is kept.
 *
 * @param data: the UDP payload.
 * @param length: its octets.
 * @param location: destination.
 * @return 0 when the message holds a position, -ENODATA for a well-formed
 * message without one (a request, or a response whose result says why),
 * -EPROTO for a message cut short.
 */
int dmrLrrp_parse(const uint8_t *data, const size_t length,
                  struct dmrLocation *location);

/**
 * Build an LRRP immediate location response: the request ID, the time of the
 * fix, the position, and the speed and heading when known.
 *
 * @param location: what to report; the time fields are used when hasTime is
 * set, the request ID when hasRequest is set.
 * @param out: destination.
 * @param size: size of the destination.
 * @return octets written on success, -EMSGSIZE if they would not fit.
 */
int dmrLrrp_buildResponse(const struct dmrLocation *location, uint8_t *out,
                          const size_t size);

/**
 * Read a LIP short location report, ETSI TS 100 392-18-1 clause 6.2.1.
 *
 * @param data: the UDP payload.
 * @param length: its octets.
 * @param location: destination.
 * @return 0 on success, -ENOTSUP for another LIP PDU, -EPROTO if the report
 * is cut short.
 */
int dmrLip_parse(const uint8_t *data, const size_t length,
                 struct dmrLocation *location);

/**
 * Build a LIP short location report.
 *
 * @param location: position, error, speed and heading to report.
 * @param out: destination, at least DMR_LIP_SHORT_LENGTH octets.
 * @param size: size of the destination.
 * @return octets written on success, -EMSGSIZE if they would not fit.
 */
int dmrLip_build(const struct dmrLocation *location, uint8_t *out,
                 const size_t size);

/** Octets of a LIP short location report: 76 bits, padded. */
#define DMR_LIP_SHORT_LENGTH 10

#ifdef __cplusplus
}
#endif

#endif /* DMR_LOCATION_H */
