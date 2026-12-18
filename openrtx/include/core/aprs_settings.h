/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef APRS_SETTINGS_H
#define APRS_SETTINGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The APRS station's settings: its SSID (the callsign is the radio's, the
 * one M17 and D-STAR send), its beacon, its path and symbol, the frequency
 * it works and its digipeater. Kept in state.aprs; stored as a versioned
 * record (aprsSettings_encode()) wherever the target keeps it: on a radio
 * whose UI is on another processor, on the radio, through core/peer.
 */

/** The record's version: bump it when a field changes meaning. */
#define APRS_SETTINGS_VERSION 1

/** Bytes of a record: the version, the length, the settings. */
#define APRS_SETTINGS_RECORD 2

/** The APRS frequency of IARU Region 2 (North America). */
#define APRS_FREQ_DEFAULT 144390000u

/** Settings of the APRS station. */
struct aprsSettings {
    uint8_t ssid;                ///< SSID after the callsign, 0-15
    uint8_t beaconMethod  : 2,   ///< enum beaconMethod
        beaconFixed       : 1,   ///< Beacon the fixed position, not GPS
        beaconCourseSpeed : 1,   ///< Course and speed in beacons
        beaconAltitude    : 1,   ///< Altitude in beacons
        _reserved         : 3;   ///< Keep zero
    uint16_t beaconInterval;     ///< Interval, or SmartBeaconing's floor, s
    uint16_t beaconMaxInterval;  ///< SmartBeaconing's ceiling, s
    uint16_t beaconErrThreshold; ///< SmartBeaconing's error, m
    char symTable;               ///< Symbol table, '/' or '\\'
    char symCode;                ///< Symbol code, e.g. '>'
    char path[20];               ///< Digipeater path, e.g. WIDE1-1,WIDE2-1
    char comment[32];            ///< Beacon comment
    int32_t fixedLat;            ///< Fixed position, microdegrees north
    int32_t fixedLon;            ///< Fixed position, microdegrees east
    uint32_t frequency;          ///< The APRS frequency, Hz
    uint8_t digiMode;            ///< enum aprsDigiMode, 0 off
    uint8_t digiDelay;           ///< Seconds a frame is held
    uint8_t digiHops;            ///< Hop limit served and tolerated
    uint8_t digiDirect;          ///< Repeat only frames heard direct
    char digiAlias[10];          ///< Extra name the digipeater answers to
} __attribute__((packed));

/** The settings a new radio starts with. */
extern const struct aprsSettings aprsSettings_default;

/**
 * Write this station's address: the callsign, and the SSID unless zero.
 *
 * @param callsign: the radio's callsign.
 * @param ssid: the SSID, 0-15.
 * @param out: where it goes, "CALL" or "CALL-SSID".
 * @param len: room in out.
 */
void aprsSettings_address(const char *callsign, uint8_t ssid, char *out,
                          size_t len);

/**
 * Lay the settings out as a record to store.
 *
 * @param s: the settings.
 * @param out: where the record goes.
 * @param size: room in out, at least aprsSettings_recordSize().
 * @return the record's length, 0 if out is too small.
 */
size_t aprsSettings_encode(const struct aprsSettings *s, uint8_t *out,
                           size_t size);

/**
 * Read a record back. A record of an older layout, shorter, takes the
 * defaults for the fields it lacks; a longer one of a later layout keeps
 * the fields this one knows; a bad one changes nothing. Out-of-range
 * values are brought back in range.
 *
 * @param s: the settings, written only on success.
 * @param rec: the record.
 * @param len: its length.
 * @return zero on success, -EINVAL for a record that is not one.
 */
int aprsSettings_decode(struct aprsSettings *s, const uint8_t *rec, size_t len);

/**
 * Bytes of a record of this layout.
 *
 * @return the size.
 */
size_t aprsSettings_recordSize(void);

#ifdef __cplusplus
}
#endif

#endif /* APRS_SETTINGS_H */
