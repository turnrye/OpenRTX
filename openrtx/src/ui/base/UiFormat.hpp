/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_UIFORMAT_HPP
#define ORTX_UI_UIFORMAT_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>
#include "base/UiText.hpp"
#include "core/cps.h"
#include "rtx/rtx.h"

namespace ortxui
{

/**
 * Get the label of an FM channel's CTCSS use: None, Encode (the TX tone),
 * Decode (the RX tone) or Both.
 *
 * @param fm: FM channel settings.
 * @return the label.
 */
UiText toneEnableLabel(const fmInfo_t &fm);

/**
 * Step an FM channel's CTCSS use through None, Decode, Encode and Both.
 *
 * @param fm: FM channel settings.
 * @param dir: +1 forward, -1 back.
 */
void stepToneEnable(fmInfo_t &fm, int8_t dir);

/**
 * Step an FM channel's CTCSS tone through the tone table, wrapping at
 * either end; the RX tone follows the TX tone.
 *
 * @param fm: FM channel settings.
 * @param dir: +1 up, -1 down.
 */
void stepTone(fmInfo_t &fm, int8_t dir);

/**
 * Format a CTCSS tone in Hz, e.g. "88.5".
 *
 * @param index: tone index in ctcss_tone.
 * @param out: output buffer.
 * @param n: output buffer size.
 */
void formatTone(uint8_t index, char *out, size_t n);

/**
 * Format a TX power, e.g. "2.5W" or "500mW".
 *
 * @param mw: power in mW.
 * @param out: output buffer.
 * @param n: output buffer size.
 */
void formatPower(uint32_t mw, char *out, size_t n);

/** TX powers the macro menu cycles through, in mW: the radio's own. */
static constexpr uint32_t POWER_STEPS_MW[] = { CONFIG_TX_POWER_STEPS_MW };

/** Highest TX power the macro menu sets, in mW. */
static constexpr uint32_t POWER_MAX_MW =
    POWER_STEPS_MW[(sizeof(POWER_STEPS_MW) / sizeof(POWER_STEPS_MW[0])) - 1];

/**
 * Get the TX power after another in the macro menu's cycle.
 *
 * @param mw: power in mW.
 * @return the next power in mW; the lowest after the highest, and after a
 * power outside the cycle.
 */
uint32_t nextPower(uint32_t mw);

/** Operating modes the macro menu cycles through: the radio's own. */
static constexpr uint8_t MODES[] = {
    OPMODE_FM,
#ifdef CONFIG_M17
    OPMODE_M17,
#endif
#ifdef CONFIG_DMR
    OPMODE_DMR,
#endif
#ifdef CONFIG_P25
    OPMODE_P25,
#endif
#ifdef CONFIG_DSTAR
    OPMODE_DSTAR,
#endif
#ifdef CONFIG_APRS
    OPMODE_APRS,
#endif
};

/**
 * The mode the message inbox runs in for a tuner's mode: APRS while the
 * other tuner receives APRS beside it (the data band), else the mode.
 *
 * @param mode: the selected tuner's mode, enum opmode.
 * @return the inbox's mode.
 */
uint8_t inboxMode(uint8_t mode);

/**
 * Tell whether the UI offers an operating mode: one it knows, which the
 * radio runs (rtx_modes(); on a UI of a radio made of several processors,
 * the modes the radio said it runs).
 *
 * @param mode: operating mode.
 * @return true if the radio runs it.
 */
bool modeAvailable(uint8_t mode);

/**
 * Get the operating mode after another in the macro menu's cycle, skipping
 * those the radio does not run.
 *
 * @param mode: operating mode.
 * @return the next mode; FM after the last, and after a mode outside the
 * cycle.
 */
uint8_t nextMode(uint8_t mode);

/** Largest DMR ID or talkgroup: they are 24 bits. */
static constexpr uint32_t ID_MAX = 0xFFFFFF;

/**
 * Read an ID typed in a text field, skipping its blank cells.
 *
 * @param text: digits, NUL terminated.
 * @param base: 10 or 16.
 * @param max: largest value accepted.
 * @return the ID, or `max` if it is larger.
 */
uint32_t parseId(const char *text, uint8_t base, uint32_t max);

/**
 * Get the label of an FM bandwidth.
 *
 * @param bandwidth: BW_12_5 or BW_25.
 * @return NFM for 12.5 kHz, FM for 25 kHz.
 */
UiText bandwidthLabel(uint8_t bandwidth);

/**
 * Get the label of an operating mode.
 *
 * @param mode: OPMODE_FM, OPMODE_DMR, OPMODE_M17, OPMODE_P25 or
 * OPMODE_DSTAR.
 * @return the label.
 */
UiText modeLabel(uint8_t mode);

} // namespace ortxui

#endif /* ORTX_UI_UIFORMAT_HPP */
