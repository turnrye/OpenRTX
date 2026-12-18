/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 SUB CPU board, beyond what sub_rf.h asks of it.
 */
#ifndef BOARD_H
#define BOARD_H

#include <stdbool.h>
#include <stdint.h>

/** Every pin at the stock app's start-up level: nothing keyed, muted. */
void board_safePins(void);

/** @return the TX key line (SCTXS). */
bool board_sctxs(void);

/** @return the burst strobe (SCTRG), high when idle. */
bool board_sctrg(void);

/** Hold the main's SCRXD low (bytes wait) or high. */
void board_attention(bool on);

/** SCACK: high ready for a burst, low taking one. */
void board_ready(bool ready);

/** Into Icom's boot block loader, for an update: never returns. */
void board_enterLoader(void) __attribute__((noreturn));

/** The reset escape, called by the start-up code before RAM is set up. */
void h8s_earlyEscape(void);

#endif /* BOARD_H */
