/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SETTINGS_H
#define SETTINGS_H

#include "hwconfig.h"
#include <stdbool.h>

/**
 * \file
 * This file contains the definition for the device settings data structure and
 * the functions to load/save its content from non-volatile memory.
 *
 * Settings are saved alternately across two partitions using an A/B partitions
 * scheme to ensure that there is always a valid copy of the settings on the
 * device. If an error occurs during the save, or if the latest copy gets
 * corruptes, there is at lease one previous copy stored in the other
 * partition.
 */

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    TIMER_OFF =  0,
    TIMER_5S  =  1,
    TIMER_10S =  2,
    TIMER_15S =  3,
    TIMER_20S =  4,
    TIMER_25S =  5,
    TIMER_30S =  6,
    TIMER_1M  =  7,
    TIMER_2M  =  8,
    TIMER_3M  =  9,
    TIMER_4M  = 10,
    TIMER_5M  = 11,
    TIMER_15M = 12,
    TIMER_30M = 13,
    TIMER_45M = 14,
    TIMER_1H  = 15
}
display_timer_t;

/**
 * Transmit timeout, the longest a single transmission lasts, in steps of
 * TX_TIMEOUT_STEP_S seconds, 0 for none. The default is 180 s, the longest
 * a DMR Tier II radio may use (ETSI TS 102 361-2 annex A, T_TO).
 */
enum txTimeout {
    TX_TIMEOUT_OFF     = 0,  ///< No transmit timeout
    TX_TIMEOUT_STEP_S  = 15, ///< Seconds in one step
    TX_TIMEOUT_DEFAULT = 12, ///< 180 s
    TX_TIMEOUT_MAX     = 40, ///< 600 s
};

/**
 * TETRA groups the radio hears besides its own: the scan list.
 */
#define TETRA_SCAN_MAX 4

/**
 * P25 trunking: what a P25 channel does with a trunking control channel.
 */
enum p25Trunk {
    P25_TRUNK_OFF     = 0, ///< A conventional channel
    P25_TRUNK_MONITOR = 1, ///< Watch the control channel, follow nothing
    P25_TRUNK_FOLLOW  = 2, ///< Follow the voice grants
    P25_TRUNK_MAX     = 2, ///< Largest value
};

/**
 * Modulation of the received P25 signal (TIA-102.BAAA-A 9.1, page 41).
 * Settings saved before the field existed read back as C4FM.
 */
enum p25Modulation {
    P25_MOD_C4FM  = 0, ///< Constant envelope 4-level FM
    P25_MOD_CQPSK = 1, ///< Linear simulcast (LSM)
    P25_MOD_MAX   = 1, ///< Largest valid value, 2 and 3 are reserved
};

/**
 * Hang time of a private call session, in steps of CALL_HANG_STEP_S
 * seconds: how long it lasts after the last transmission, ours or the
 * peer's, before the radio is back on its talkgroup.
 */
enum callHang {
    CALL_HANG_STEP_S  = 5,  ///< Seconds in one step
    CALL_HANG_MIN     = 1,  ///< 5 s
    CALL_HANG_DEFAULT = 2,  ///< 10 s
    CALL_HANG_MAX     = 24, ///< 120 s
};

struct oldSettings
{
    uint8_t brightness;           // Display brightness
    uint8_t contrast;             // Display contrast
    uint8_t sqlLevel;             // Squelch level
    uint8_t voxLevel;             // Vox level
    int8_t  utc_timezone;         // Timezone, in units of half hours
    bool    gps_enabled;          // GPS active
    char    callsign[10];         // Plaintext callsign
    uint8_t display_timer   : 4,  // Standby timer
            m17_can         : 4;  // M17 CAN
    uint8_t vpLevel         : 3,  // Voice prompt level
            vpPhoneticSpell : 1,  // Phonetic spell enabled
            macroMenuLatch  : 1,  // Automatic latch of macro menu
            _reserved       : 3;
    bool    m17_can_rx;           // Check M17 CAN on RX
    char    m17_dest[10];         // M17 destination
    bool    showBatteryIcon;      // Battery display true: icon, false: percentage
    bool    gpsSetTime;           // Use GPS to ajust RTC time
    char    M17_meta_text[53];    // M17 Meta Text to send
}
__attribute__((packed));

typedef struct oldSettings settings_t;

/**
 * Device settings data structure.
 *
 * Updating the data structure MUST be done according to the following rules:
 * - obsolete fields are never removed;
 * - new fields have to be added at the end of the structure;
 * - for entries requiring less than 8 bits, use bitfields;
 * - do not use bool for true/false settings entries.
 */
struct settings
{
    uint8_t  brightness;           ///< Display brightness
    uint8_t  contrast;             ///< Display contrast
    uint8_t  voxLevel;             ///< Vox level
    int8_t   utc_timezone;         ///< Timezone, in units of half hours
    char     callsign[12];         ///< Plaintext callsign
    uint32_t display_timer   : 4,  ///< Standby timer
             vpLevel         : 3,  ///< Voice prompt level
             vpPhoneticSpell : 1,  ///< Phonetic spell enabled
             macroMenuLatch  : 1,  ///< Automatic latch of macro menu
             gps_enabled     : 1,  ///< GPS active
             gpsSetTime      : 1,  ///< Use GPS to ajust RTC time
             m17_can_rx      : 1,  ///< Check M17 CAN on RX
             showBatteryIcon : 1,  ///< Battery display true: icon, false: percentage
             highContrast    : 1,  ///< High Contrast UI theme (colour only)
             crispText       : 1,  ///< Crisp text (colour only)
             _reserved       : 17; ///< Reserved for future use, keep set to 0
    uint32_t dmr_id;               ///< Radio DMR ID, 0 when unset
    uint32_t dmr_talkgroup;        ///< Default DMR TX talkgroup
    uint8_t  dmr_colorcode    : 4, ///< DMR color code, 0 to 15
             dmr_timeslot     : 1, ///< DMR timeslot, 0 = TS1, 1 = TS2
             dmr_rx_promisc   : 1, ///< Accept any talkgroup on RX
             dmr_private_call : 1, ///< Transmit private calls, not group calls
             dmr_alias_off    : 1; ///< Send no talker alias
    uint32_t p25_srcId;            ///< P25 source ID
    uint32_t p25_dstId;            ///< P25 destination ID or talkgroup
    uint16_t p25_nac;              ///< P25 network access code, 12 bits
    uint8_t  p25_dst_check    : 1, ///< Check the P25 destination ID on RX
             _p25_retired     : 1, ///< Was the call type; unused
             p25_emergency    : 1, ///< P25 emergency state, off at power-on
             p25_mod          : 2, ///< P25 receive modulation, enum p25Modulation
             _p25_reserved    : 3; ///< Reserved for future use, keep set to 0
    uint8_t  tx_timeout;           ///< Transmit timeout, enum txTimeout steps
    uint8_t  p25_trunk        : 2, ///< P25 trunking, enum p25Trunk
             p25_net_time_off : 1, ///< Do not set the clock from P25 trunking
             _p25_trunk_unused: 5; ///< Reserved for future use, keep set to 0
    uint8_t  call_hang       : 5,  ///< Private call hang time, enum callHang
             call_answer_off : 1,  ///< Do not answer a private call received
             _call_reserved  : 2;  ///< Reserved for future use, keep set to 0
    char     dstar_suffix[5];      ///< D-STAR suffix of the callsign
    char     dstar_ur[9];          ///< D-STAR UR: CQCQCQ, a callsign or command
    char     dstar_rpt1[9];        ///< D-STAR RPT1: the repeater, or DIRECT
    char     dstar_rpt2[9];        ///< D-STAR RPT2: its gateway, or DIRECT
    char     dstar_message[21];    ///< D-STAR slow data text message
    uint32_t tetra_issi;           ///< TETRA individual identity, 0 when unset
    uint32_t tetra_dstId;          ///< TETRA group or unit we call
    uint16_t tetra_mcc;            ///< TETRA country code, 10 bits
    uint16_t tetra_mnc;            ///< TETRA network code, 14 bits
    uint8_t  tetra_direct       : 1, ///< TETRA direct mode, not trunked
             tetra_private_call : 1, ///< Call a TETRA unit, not a group
             tetra_rx_all       : 1, ///< Play every TETRA call
             _tetra_reserved    : 5; ///< Reserved for future use, keep set to 0
    uint32_t tetra_scan[TETRA_SCAN_MAX]; ///< TETRA groups heard besides ours
}
__attribute__((packed));

/**
 * Largest TETRA short subscriber identity: the 24 bit value with all bits
 * set is the broadcast address.
 */
#define TETRA_SSI_MAX 0xFFFFFEu

/**
 * Largest TETRA mobile country code and mobile network code.
 */
#define TETRA_MCC_MAX 1023u
#define TETRA_MNC_MAX 16383u

/**
 * The TETRA network identity radios leave the factory with, 901 being the
 * country code of the international networks.
 */
#define TETRA_MCC_DEFAULT 901u
#define TETRA_MNC_DEFAULT 9999u

static const struct settings default_settings =
{
    100,                          // Brightness
#ifdef CONFIG_SCREEN_CONTRAST
    CONFIG_DEFAULT_CONTRAST,      // Contrast
#else
    255,                          // Contrast
#endif
    0,                            // Vox level
    0,                            // UTC Timezone
    "N0CALL",                     // Default callsign
    TIMER_30S,                    // 30 seconds
    0,                            // Voice prompts off
    false,                        // Phonetic spell off
    true,                         // Automatic latch of macro menu enabled
    false,                        // GPS disabled
    false,                        // Don't update RTC with GPS
    false,                        // Do not check M17 CAN on RX
    false,                        // No battery icon
    false,                        // High-contrast theme off
    false,                        // Crisp text off
    0,                            // not used
    0,                            // DMR ID unset
    9,                            // DMR talkgroup, 9 = local
    1,                            // DMR color code
    1,                            // DMR timeslot, TS2
    1,                            // Accept any talkgroup on RX
    0,                            // DMR group calls
    0,                            // Send the callsign as talker alias
    0,                            // P25 source ID unset
    1,                            // P25 talkgroup 1, the TIA default
    0x293,                        // P25 NAC, the default $293
    0,                            // P25 destination check off
    0,                            // Was the call type
    0,                            // P25 emergency state off
    P25_MOD_C4FM,                 // P25 receive modulation C4FM
    0,                            // not used
    TX_TIMEOUT_DEFAULT,           // Transmit timeout, 180 s
    P25_TRUNK_OFF,                // P25 trunking off
    0,                            // Clock set from P25 trunking
    0,                            // not used
    CALL_HANG_DEFAULT,            // Private call hang time, 10 s
    0,                            // Answer private calls received
    0,                            // not used
    "",                           // No D-STAR suffix
    "CQCQCQ",                     // D-STAR UR, a call to all
    "DIRECT",                     // D-STAR RPT1, simplex
    "DIRECT",                     // D-STAR RPT2, simplex
    "OpenRTX",                    // Default D-STAR message
    0,                            // TETRA identity unset
    1,                            // TETRA group 1
    TETRA_MCC_DEFAULT,            // TETRA country code of the test networks
    TETRA_MNC_DEFAULT,            // TETRA network code
    1,                            // TETRA direct mode
    0,                            // TETRA group calls
    1,                            // Play every TETRA call
    0,                            // not used
    { 0, 0, 0, 0 },               // TETRA scan list empty
};

/**
 * Largest P25 talkgroup: talkgroups are 16 bits, from 1 to $FFFF
 * (TIA-102.AABF-D 7.4, page 31; TIA-102.BAAD-B 6.1.1.1, page 24).
 */
#define P25_TALKGROUP_MAX 0xFFFFu

/**
 * Largest P25 unit ID sent on the air: source IDs run from 1 to 9,999,999
 * (TIA-102.BAAD-B 6.1.1.1, page 24); 0 leaves the ID unset.
 */
#define P25_UNIT_ID_MAX 9999999u

/**
 * Initialize a settings storage.
 *
 * @param devA: NVM device number for storage partition A
 * @param partA: partition number for storage partition A
 * @param devB: NVM device number for storage partition B
 * @param partB: partition number for storage partition B
 * @return 0 if successful, a negative error code otherwise
 */
int settings_init(const uint32_t devA, const uint32_t partA,
                  const uint32_t devB, const uint32_t partB);

/**
 * Initialize a settings storage using a single partition.
 *
 * @param dev: NVM device number
 * @param part: partition number
 * @return 0 if successful, a negative error code otherwise
 */
#define settings_initSingle(dev, part) \
    settings_init(dev, part, NVM_DEVICE_NONE, NVM_PART_WHOLE_DEVICE)

/**
 * Load device settings from non-volatile memory.
 *
 * @param settings: pointer to settings data structure
 * @return 0 if successful, a negative error code otherwise
 */
int settings_load(struct settings *settings);

/**
 * Save device settings to non-volatile memory.
 * Will not perform any actual write if the settings haven't changed.
 *
 * @param settings: pointer to settings data structure
 * @return 0 if successful, a negative error code otherwise
 */
int settings_save(const struct settings *settings);

#ifdef __cplusplus
}
#endif

#endif /* SETTINGS_H */
