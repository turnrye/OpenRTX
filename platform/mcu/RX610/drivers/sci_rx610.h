/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * RX610 SCI, asynchronous 8N1: polled TX, RX through the RXI interrupt into
 * a ring buffer (SCI1 and SCI5).
 */
#ifndef SCI_RX610_H
#define SCI_RX610_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Start an SCI channel with raw BRR/SEMR values.
 *
 * @param ch: channel, 0..6; RX is buffered for 1 and 5 only.
 * @param brr: bit rate register.
 * @param semr: serial extended mode register.
 */
void sci_init(int ch, uint8_t brr, uint8_t semr);

/**
 * Send one byte, waiting for the transmit buffer.
 *
 * @param ch: channel.
 * @param c: byte.
 */
void sci_putc(int ch, uint8_t c);

/**
 * Take one received byte.
 *
 * @param ch: channel.
 * @return the byte, -1 if none.
 */
int sci_getc(int ch);

/**
 * Read a byte straight from the receiver, for use with interrupts masked:
 * the ring and the hook are bypassed. A receive error is cleared and the
 * byte dropped.
 *
 * @param ch: SCI channel.
 * @return the byte, -1 if none is waiting, SCI_OVERRUN or SCI_FRAMING
 * (framing or parity) after a receive error.
 */
#define SCI_OVERRUN (-2)
#define SCI_FRAMING (-3)

int sci_pollGetc(int ch);

/**
 * Called from the RXI interrupt for every received byte, before buffering.
 * Weak, default does nothing.
 *
 * @param ch: channel.
 * @param c: byte.
 */
void sci_rxHook(int ch, uint8_t c);

#ifdef __cplusplus
}
#endif

#endif /* SCI_RX610_H */
