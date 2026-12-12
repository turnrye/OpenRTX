/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTX_ID5100_PROXY_H
#define RTX_ID5100_PROXY_H

#include <stdint.h>
#include <stdbool.h>
#include "core/datetime.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Head side of the ID-5100 head <-> main link. Besides implementing rtx.h
 * by forwarding to the main unit, it holds the platform values that the main
 * unit owns. All getters return the last value reported by the main unit, or
 * zero/false before the first report or after the link is lost.
 */

/**
 * @return supply voltage reported by the main unit, in mV.
 */
uint16_t rtxProxy_getVbat();

/**
 * @return microphone level reported by the main unit.
 */
uint8_t rtxProxy_getMicLevel();

/**
 * @return true if the main unit reports PTT pressed.
 */
bool rtxProxy_getPtt();

/**
 * Get the time kept by the main unit RTC.
 *
 * @param time: filled with the last time reported, left untouched if none.
 * @return true if a time was reported since the link came up.
 */
bool rtxProxy_getTime(datetime_t *time);

/**
 * Queue a new time for the main unit RTC, sent by the rtx task.
 *
 * @param time: new time.
 */
void rtxProxy_setTime(const datetime_t time);

/**
 * Ask the main unit to power the radio down, sent immediately.
 */
void rtxProxy_shutdown();

/**
 * @return true while HELLO_ACK has been received and frames keep coming.
 */
bool rtxProxy_linkUp();

#ifdef __cplusplus
}
#endif

#endif /* RTX_ID5100_PROXY_H */
