/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTX_ID5100_PROXY_H
#define RTX_ID5100_PROXY_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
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
 * The HM-207's keys as they arrived in the last RTX_STATUS: LINK_ST_MIC_UP
 * and/or LINK_ST_MIC_DOWN while held.
 *
 * @return the flag bits.
 */
uint8_t rtxProxy_getMicKeys();

/**
 * The HM-207's nine decoded keys, bit n = mic_keys.h's key n held, from the
 * MIC_KEY frames (the two flag bits of getMicKeys are its subset).
 */
uint16_t rtxProxy_getMicKeysFull();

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
 * @return true once the main unit has sent POWER_OFF: the radio is about to
 * lose power, and the head shuts down.
 */
bool rtxProxy_powerOff();

/**
 * @return true while HELLO_ACK has been received and frames keep coming.
 */
bool rtxProxy_linkUp();

/**
 * Start USART3 and the link receiver, once; rtx_init() and the storage proxy
 * both call it, whichever runs first.
 */
void rtxProxy_linkStart();

/**
 * Send one frame to the main unit.
 *
 * @param type: message type.
 * @param body: message body, may be NULL when len is 0.
 * @param len: body length.
 */
void rtxProxy_send(const uint8_t type, const uint8_t *body, const size_t len);

/**
 * Take the frames received so far, handling each as the rtx task does.
 * Takes the receive lock.
 */
void rtxProxy_poll();

/**
 * Take and release the receive lock, under which frames are handled.
 */
void rtxProxy_lock();
void rtxProxy_unlock();

#ifdef __cplusplus
}
#endif

#endif /* RTX_ID5100_PROXY_H */
