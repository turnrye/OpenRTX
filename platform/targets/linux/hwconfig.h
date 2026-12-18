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

/* Screen has adjustable brightness, unless the device hosting it owns the
 * backlight: a phone dims and sleeps its screen by its own settings, so the
 * build for one defines CONFIG_SCREEN_HOST_BACKLIGHT and the firmware has
 * neither a brightness nor a standby timer. */
#ifndef CONFIG_SCREEN_HOST_BACKLIGHT
#define CONFIG_SCREEN_BRIGHTNESS
#endif

/* Anti-aliased fonts on the colour emulator; the pixel format comes from the
 * build. */
#ifdef CONFIG_PIX_FMT_RGB565
#define CONFIG_FONT_AA
#endif

/* Battery type */
#define CONFIG_BAT_LIPO
#define CONFIG_BAT_NCELLS 2

/* The codeplug file can be written */
#define CONFIG_CPS_WRITE

/* A second tuner, so the code of two-receiver radios is built and tested */
#define CONFIG_DUAL_RX

/* Device supports M17 mode */
#define CONFIG_M17

/* In M17 mode a reflector, when one is configured, takes the place of the
 * radio: see README.md */
#define CONFIG_M17_REFLECTOR

/* Device supports DMR mode */
#define CONFIG_DMR

/* Device supports D-STAR mode, on the modem engine */
#define CONFIG_DSTAR

/* D-STAR acquires on bit patterns: the modem engine builds that path */
#define CONFIG_MODEM_PATTERN

/* APRS: the AFSK1200 modem on the baseband, its packet mode and its
 * stations */
#define CONFIG_APRS

/* The modem engine takes symbols from, and sends them to, a remote modem */
#define CONFIG_MODEM_SYMBOLS

#ifdef __cplusplus
}
#endif

/* Message inbox and M17 SMS. */
#define CONFIG_MESSAGES
#define CONFIG_M17_SMS

/* The keypad keys come from the build: the variants model different radios */

#endif /* HWCONFIG_H */
