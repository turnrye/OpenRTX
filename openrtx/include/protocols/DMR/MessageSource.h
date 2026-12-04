/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_MESSAGESOURCE_H
#define DMR_MESSAGESOURCE_H

#include "core/messages.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Protocol source translating between DMR text messages and message inbox
 * entries, to be registered with messages_registerSource().
 *
 * Addresses are DMR IDs in decimal, a group's with a leading '#': "3110001"
 * for a radio, "#91" for talkgroup 91. The message type is the text format,
 * an enum dmrTextFormat: ETSI text unless said otherwise. A text to a group
 * goes as unconfirmed data at rate 1/2, one to a radio as confirmed data at
 * rate 3/4, as MOTOTRBO radios send them.
 */
extern const struct messageSrc dmr_text_src;

#ifdef __cplusplus
}
#endif

#endif /* DMR_MESSAGESOURCE_H */
