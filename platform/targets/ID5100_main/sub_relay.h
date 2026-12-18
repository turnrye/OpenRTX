/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SUB_RELAY_H
#define SUB_RELAY_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Relay the SUB's update between the [DATA] port and the SUB, as the stock
 * main does after 34 84 01 (FUN_fff03867): send the SUB application FB 02
 * FE, which hands the SUB to Icom's boot block loader, then pass bytes both
 * ways over the per-byte handshake, unchanged. The SUB's side ends with
 * "EXIT ", "RESET" or "ERROR" (matched without bit 7); two seconds after
 * any of them, after two minutes with no byte either way, or after 30 s
 * of bytes the SUB does not take, this CPU resets, and the SUB with it.
 * Does not return.
 *
 * Every interrupt stays masked and both ends are polled, as in
 * headRelay_run(). A byte the SUB asks to send goes first: the loader
 * drops a byte that comes while it is asking (0x11B0).
 */
void subRelay_run() __attribute__((noreturn));

/**
 * Print what the last SUB relay did (it survives the reset that ends it).
 *
 * @param put: prints a line.
 */
void subRelay_report(void (*put)(const char *));

#ifdef __cplusplus
}
#endif

#endif /* SUB_RELAY_H */
