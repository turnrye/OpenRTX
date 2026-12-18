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

/**
 * @return true once the [DATA] port asked (34 84 01, answered AA) for the
 * SUB's update to be relayed to it (sub_relay.h).
 */
bool console_subRelayAsked();

/**
 * Send a string on the [DATA] port (SCI5).
 */
void puts5(const char *s);

/**
 * Reset into Icom's update loader (the recovery magic that _PowerON_Reset
 * checks, then a watchdog-forced internal reset). The console's
 * 'bootloader' command and the CAT 'LD;' command both come here; the
 * [DATA]-break escape remains the last-resort path.
 */
void enterBootloader();

/**
 * Run one CAT command (FT-991A cut-out: FA/FB/MD/SQ/SM/TX/ID/AI/PS/IF), the
 * ';' already stripped; answers on the [DATA] port. False when the line does
 * not look like CAT, so the text console can have it.
 */
bool catRun(char *line, size_t len);

#endif /* CONSOLE_H */
