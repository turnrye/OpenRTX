/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef STATIONS_H
#define STATIONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Registry of stations heard, one record per callsign, latest state wins:
 * where a station is, when and on which carriers it was last heard. It owns
 * the storage, as the message inbox does; each carrier only translates what
 * it hears into a record. The units are those of gps_t, so a GPS fix or a
 * position heard on any carrier lands here without a conversion of its own.
 * Kept newest first, in RAM only. UI thread only.
 */

/** Longest callsign, with the NUL. */
#define STATION_CALL_LEN 10

/** Longest status or name text kept, with the NUL. */
#define STATION_TEXT_LEN 44

/** Which fields of a record hold a value. */
enum stationValid {
    STATION_HAS_POSITION = 1, ///< Latitude and longitude.
    STATION_HAS_ALTITUDE = 2, ///< Altitude.
    STATION_HAS_VELOCITY = 4, ///< Course and speed together.
};

/** Where the record was heard. */
enum stationCarrier {
    STATION_CARRIER_M17 = 0, ///< M17 voice or packet stream.
    STATION_CARRIER_DMR,     ///< DMR call or packet data.
    STATION_CARRIER_DSTAR,   ///< D-STAR transmission.
    STATION_CARRIER_TETRA,   ///< TETRA call or short data.
};

struct station {
    int32_t latitude;            ///< Millionths of a degree, positive north.
    int32_t longitude;           ///< Millionths of a degree, positive east.
    uint32_t lastHeard;          ///< Seconds of system tick.
    int16_t altitude;            ///< Metres.
    uint16_t speed;              ///< km/h.
    int16_t course;              ///< Degrees, 0-359.
    uint8_t valid;               ///< enum stationValid bits.
    uint8_t carrier;             ///< enum stationCarrier last heard on.
    uint8_t carriers;            ///< Bit (1 << carrier) per carrier heard on.
    char call[STATION_CALL_LEN]; ///< Callsign, or a DMR ID in decimal.
    char text[STATION_TEXT_LEN]; ///< Last status text or name, or empty.
};

/**
 * Allocate an empty registry of CONFIG_STATIONS_MAX records.
 *
 * @return 0 on success, -ENOMEM if the records cannot be allocated; the
 * registry then stays empty.
 */
int stations_init(void);

/**
 * Release the registry.
 */
void stations_terminate(void);

/**
 * Get the record for a callsign, created if there is none, moved to the front
 * and stamped with the time. With the table full the oldest is dropped.
 * Fields other than call, carrier, carriers and lastHeard are left for the
 * caller.
 *
 * @param call: callsign, case is ignored.
 * @param carrier: enum stationCarrier it was heard on.
 * @param now: current time, in seconds.
 * @return the record, or NULL on a bad callsign or an empty registry.
 */
struct station *stations_update(const char *call, uint8_t carrier,
                                uint32_t now);

/**
 * Forget a station.
 *
 * @param call: callsign, case is ignored.
 */
void stations_remove(const char *call);

/**
 * Drop every record not heard for longer than a given age.
 *
 * @param now: current time, in seconds.
 * @param maxAge: oldest age kept, in seconds.
 */
void stations_expire(uint32_t now, uint32_t maxAge);

/**
 * Find the record for a callsign.
 *
 * @param call: callsign, case is ignored.
 * @return the record, or NULL if the station was not heard.
 */
struct station *stations_find(const char *call);

/**
 * Get the number of stations in the registry.
 *
 * @return the number of records.
 */
size_t stations_count(void);

/**
 * Get a record by position, newest first.
 *
 * @param idx: position.
 * @return the record, or NULL if out of range.
 */
const struct station *stations_get(size_t idx);

#ifdef __cplusplus
}
#endif

#endif /* STATIONS_H */
