/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRA_MESSAGE_SOURCE_H
#define TETRA_MESSAGE_SOURCE_H

#include "core/messages.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Protocol source translating between TETRA short data messages, text and
 * status, and message inbox entries, to be registered with
 * messages_registerSource().
 */
extern const struct messageSrc tetra_sds_src;

#ifdef __cplusplus
}
#endif

#endif /* TETRA_MESSAGE_SOURCE_H */
