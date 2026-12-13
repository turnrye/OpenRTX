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
 * Send a string on the [DATA] port (SCI5).
 */
void puts5(const char *s);

/**
 * Reset into Icom's update loader (the recovery magic that _PowerON_Reset
 * checks, then a watchdog-forced internal reset), for the console's
 * 'bootloader' command.
 */
void enterBootloader();

#endif /* CONSOLE_H */
