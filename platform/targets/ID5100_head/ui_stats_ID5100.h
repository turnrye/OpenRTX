/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef UI_STATS_ID5100_H
#define UI_STATS_ID5100_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Fill a DEBUG_STATS body with the window since the last call, and start a
 * new one.
 *
 * @param body: output, LINK_DEBUG_STATS_LEN bytes.
 * @return body length.
 */
size_t uiStats_report(uint8_t *body);

/**
 * Mark the release of an injected tap, for its release to screen latency.
 *
 * @param lateMs: how long ago the tap was released.
 */
void uiStats_tapReleased(uint32_t lateMs);

#ifdef __cplusplus
}
#endif

#endif /* UI_STATS_ID5100_H */
