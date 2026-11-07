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
            _dmr_reserved   : 1;
    uint8_t  p25_preamble;        // P25 TX preamble, a p25_preamble_t
    uint8_t  p25_tx_level;        // P25 TX baseband level
    uint32_t p25_srcId;           // P25 source ID
    uint32_t p25_dstId;           // P25 destination ID or talkgroup
    uint16_t p25_nac;             // P25 network access code, 12 bits
    uint8_t  p25_rx_invert  : 1,  // P25 RX signal inversion
             p25_tx_invert  : 1,  // P25 TX signal inversion
             p25_dst_check  : 1,  // Check the P25 destination ID on RX
             _p25_reserved  : 5;
}
__attribute__((packed)) settings_t;

/*
 * P25 TX preambles, a bring-up aid: short (120 ms) and long (212.5 ms)
 * variants of three patterns. EFJ is the unmodulated carrier an EF Johnson
 * radio sends, Kenwood the fielded +3,+3,-3,-3 square wave and TIA the
 * alternating +-3 preamble.
 */
enum p25_preamble_t
{
    P25_PREAMBLE_EFJ_SHORT = 0,
    P25_PREAMBLE_EFJ_LONG,
    P25_PREAMBLE_KENWOOD_SHORT,
    P25_PREAMBLE_KENWOOD_LONG,
    P25_PREAMBLE_TIA_SHORT,
    P25_PREAMBLE_TIA_LONG,
    P25_PREAMBLE_NUM
};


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
    0,                            // not used
    P25_PREAMBLE_KENWOOD_SHORT,   // P25 preamble, +3,+3,-3,-3 x 144
    166,                          // P25 TX level, +-1800 Hz on the CS7000P
    0,                            // P25 source ID unset
    0,                            // P25 destination ID unset
    0x293,                        // P25 NAC, the default $293
    1,                            // P25 RX inverted
    0,                            // P25 TX not inverted
    0,                            // P25 destination check off
    0,                            // not used
};

#endif /* SETTINGS_H */
