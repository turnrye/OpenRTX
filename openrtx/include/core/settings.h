/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SETTINGS_H
#define SETTINGS_H

#include "hwconfig.h"
#include <stdbool.h>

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

typedef struct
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
            highContrast    : 1,  // High Contrast UI theme (colour only)
            crispText       : 1,  // Crisp text (colour only)
            _reserved       : 1;
    bool    m17_can_rx;           // Check M17 CAN on RX
    char    m17_dest[10];         // M17 destination
    bool    showBatteryIcon;      // Battery display true: icon, false: percentage
    bool    gpsSetTime;           // Use GPS to ajust RTC time
    char    M17_meta_text[53];    // M17 Meta Text to send
    uint32_t dmr_id;              // Radio DMR ID, 0 when unset
    uint32_t dmr_talkgroup;       // Default DMR TX talkgroup
    uint8_t dmr_colorcode   : 4,  // DMR color code, 0 to 15
            dmr_timeslot    : 1,  // DMR timeslot, 0 = TS1, 1 = TS2
            dmr_rx_promisc  : 1,  // Accept any talkgroup on RX
            dmr_private_call: 1,  // Transmit private calls, not group calls
            dmr_alias_off   : 1;  // Send no talker alias
    uint32_t p25_srcId;           // P25 source ID
    uint32_t p25_dstId;           // P25 destination ID or talkgroup
    uint16_t p25_nac;             // P25 network access code, 12 bits
    uint8_t  p25_dst_check    : 1,  // Check the P25 destination ID on RX
             p25_private_call : 1,  // Transmit unit-to-unit calls
             p25_emergency    : 1,  // P25 emergency state, off at power-on
             _p25_reserved    : 5;
    uint8_t  tx_timeout;            // Transmit timeout, enum txTimeout steps
    uint8_t  call_hang       : 5,   // Private call hang time, enum callHang
             call_answer_off : 1,   // Do not answer a private call received
             _call_reserved  : 2;
}
__attribute__((packed)) settings_t;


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
 * Largest P25 destination the settings can call: a unit ID for a
 * unit-to-unit call, a talkgroup for a group call.
 *
 * @param settings: the settings.
 * @return the largest destination ID.
 */
static inline uint32_t settings_p25DstMax(const settings_t *settings)
{
    return settings->p25_private_call ? P25_UNIT_ID_MAX : P25_TALKGROUP_MAX;
}

static const settings_t default_settings =
{
    100,                          // Brightness
#ifdef CONFIG_SCREEN_CONTRAST
    CONFIG_DEFAULT_CONTRAST,      // Contrast
#else
    255,                          // Contrast
#endif
    3,                            // Squelch level, 3 = S3
    0,                            // Vox level
    0,                            // UTC Timezone
    false,                        // GPS enabled
    "N0CALL",                     // Default callsign
    TIMER_30S,                    // 30 seconds
    0,                            // M17 CAN
    0,                            // Voice prompts off
    0,                            // Phonetic spell off
    1,                            // Automatic latch of macro menu enabled
    0,                            // High-contrast theme off
    0,                            // Crisp text off
    0,                            // not used
    false,                        // Check M17 CAN on RX
    "",                           // Empty M17 destination
    false,                        // Display battery icon
    false,                        // Update RTC with GPS
    "OpenRTX",                    // Default M17 meta text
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
    0,                            // P25 group calls
    0,                            // P25 emergency state off
    0,                            // not used
    TX_TIMEOUT_DEFAULT,           // Transmit timeout, 180 s
    CALL_HANG_DEFAULT,            // Private call hang time, 10 s
    0,                            // Answer private calls received
    0,                            // not used
};

#endif /* SETTINGS_H */
