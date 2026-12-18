/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * RX610 SCI, asynchronous 8N1: polled TX, RX through the RXI interrupt into
 * a ring buffer (SCI1 and SCI5). Clock-synchronous mode (the ID-5100's
 * SCI3 link to the C5517 DSP) is set up by sci_initSync with the caller's
 * register values; its bit order and framing live with the caller.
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
 * Start an SCI channel in clock-synchronous mode, the CPU as the clock
 * master: raw SMR/SCMR register values, the bit rate from BRR at the CKS
 * selected in SMR. RX is interrupt-buffered as in sci_init; TX stays
 * polled (sci_putc writes TDR and the clocks follow).
 *
 * @param ch: channel, 0..6; RX is buffered for 1, 3 and 5.
 * @param smr: serial mode register, CM set for clock-synchronous.
 * @param brr: bit rate register.
 * @param scmr: serial extended mode register (bit order, TxD direction).
 * @param semr: serial extended mode register.
 */
void sci_initSync(int ch, uint8_t smr, uint8_t brr, uint8_t scmr, uint8_t semr);

/**
 * Send one byte, waiting for the transmit buffer.
 *
 * @param ch: channel.
 * @param c: byte.
 */
void sci_putc(int ch, uint8_t c);

/**
 * Send one byte if the transmit buffer is free, without waiting: for a
 * stream written from a thread that must keep its own timing.
 *
 * @param ch: channel.
 * @param c: byte.
 * @return 0, or -EAGAIN when the buffer is still full.
 */
int sci_tryPutc(int ch, uint8_t c);

/**
 * Write one byte to a clock-synchronous channel as the ID-5100's stock
 * firmware drives its DSP link: the transmit register only, the status
 * register untouched (its TDRE clears on the write). The caller knows the
 * channel is ready, as it writes from the receive interrupt of the byte
 * before.
 *
 * @param ch: channel.
 * @param c: byte.
 */
void sci_writeSync(int ch, uint8_t c);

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
