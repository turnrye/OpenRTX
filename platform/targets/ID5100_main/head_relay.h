/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef HEAD_RELAY_H
#define HEAD_RELAY_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Relay the head's update between the [DATA] port and the head, as the stock
 * main does after 34 84 02: send the head to Icom's loader, then pass bytes
 * both ways unchanged. The head's RAM flasher ends with "EXIT " (reset into
 * the new image), "RESET" or "ERROR"; two seconds after any of them, or after
 * a minute with no byte either way, this CPU resets. Does not return.
 *
 * Every interrupt stays masked and both SCIs are polled: nothing else runs,
 * so no byte is lost to a masked receive interrupt and no frame reaches the
 * head with a gap in it. Time is kept by polling the kernel tick's compare
 * flag.
 */
void headRelay_run() __attribute__((noreturn));

/**
 * Print what the last relay did (it survives the reset that ends it).
 *
 * @param put: prints a line.
 */
void headRelay_report(void (*put)(const char *));

#ifdef __cplusplus
}
#endif

#endif /* HEAD_RELAY_H */
