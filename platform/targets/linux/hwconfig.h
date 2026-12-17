/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef HWCONFIG_H
#define HWCONFIG_H

#ifdef __cplusplus
extern "C" {
#endif

/* Module17 hardware info flags, required by Module17 UI emulator target */
enum Mod17Flags {
    MOD17_FLAGS_HMI_PRESENT = 1,
    MOD17_FLAGS_SOFTPOT = 2,
};

/* Screen has adjustable brightness */
#define CONFIG_SCREEN_BRIGHTNESS

/* Anti-aliased fonts on the colour emulator; the pixel format comes from the
 * build. */
#ifdef CONFIG_PIX_FMT_RGB565
#define CONFIG_FONT_AA
#endif

/* Battery type */
#define CONFIG_BAT_LIPO
#define CONFIG_BAT_NCELLS 2

/* Device supports M17 mode */
#define CONFIG_M17

/* Device supports DMR mode */
#define CONFIG_DMR

/* Device supports D-STAR mode, on the M17 baseband path */
#define CONFIG_DSTAR

/* D-STAR acquires on bit patterns: the modem engine builds that path */
#define CONFIG_MODEM_PATTERN

/* The modem engine runs the sequence detector of Equaliser::MLSE profiles */
#define CONFIG_MODEM_MLSE

/* The modem engine takes symbols from, and sends them to, a remote modem */
#define CONFIG_MODEM_SYMBOLS

/* CAT control over a pseudo-terminal */
#define CONFIG_CAT
extern const struct chardev_ops cat_chardev;

#ifdef __cplusplus
}
#endif

/* Message inbox, M17 SMS, DMR text messages and P25 SMS. */
#define CONFIG_MESSAGES
#define CONFIG_M17_SMS
#define CONFIG_DMR_TEXT
#define CONFIG_P25_SMS

/* Station list: stations heard on any carrier, in RAM. */
#define CONFIG_STATIONS
#define CONFIG_STATIONS_MAX 64

/* The keypad keys come from the build: the variants model different radios */

#endif /* HWCONFIG_H */
