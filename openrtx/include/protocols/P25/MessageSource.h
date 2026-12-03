/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_MESSAGE_SOURCE_H
#define P25_MESSAGE_SOURCE_H

#include "core/messages.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Protocol source translating between P25 text messages and message inbox
 * entries, to be registered with messages_registerSource().
 */
extern const struct messageSrc p25_sms_src;

#ifdef __cplusplus
}
#endif

#endif /* P25_MESSAGE_SOURCE_H */
