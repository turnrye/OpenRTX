/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_VOICEFRAME_H
#define DMR_VOICEFRAME_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Length of a DMR AMBE voice frame, in bytes: the 72 bits of one 20ms frame as
 * sent on air, three of them making up the payload of a voice burst.
 */
#define DMR_VOICE_FRAME_LENGTH 9

/**
 * The AMBE frame radios send when there is no voice: the fixed, public
 * pattern every receiver decodes as silence.
 */
extern const uint8_t DMR_VOICE_SILENCE_FRAME[DMR_VOICE_FRAME_LENGTH];

#ifdef __cplusplus
}
#endif

#endif /* DMR_VOICEFRAME_H */
