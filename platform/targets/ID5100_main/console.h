/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef CONSOLE_H
#define CONSOLE_H

/**
 * Start the [DATA] port (SCI5): stock-updater hand-off and debug console.
 */
void console_init();

/**
 * Run any complete console command line (call from a thread, not an ISR).
 */
void console_poll();

/**
 * @return true once the [DATA] port asked (34 84 02, answered AA) for the head's
 * update to be relayed to it.
 */
bool console_relayAsked();

#endif /* CONSOLE_H */
