/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The SUB link (port H) one byte at a time, as Icom's boot block loader and
 * OpenRTX's RAM flasher take it (sub_update.md): for the SUB's update and
 * the [DATA] relay. The caller holds the link (subLink_take()): the radio
 * driver sends nothing, and Id5100Bus's lock keeps every other frame out.
 */
#ifndef ID5100_SUB_LINK_H
#define ID5100_SUB_LINK_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "sub_update.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Take the SUB link: no register frames, no key-up (Radio::holdSubLink()),
 * and Id5100Bus's link lock (subLock()).
 *
 * @return false while transmitting (nothing taken).
 */
bool subLink_take();

/**
 * Give the link back (subUnlock(), Radio::releaseSubLink()).
 *
 * @param restarted: the SUB was reset: ping and register image again.
 */
void subLink_give(bool restarted);

/**
 * One byte to the SUB: SCTRG low, wait for SCACK low (the SUB armed its
 * receiver), clock the byte LSB first, SCTRG high.
 *
 * @param b: the byte.
 * @param waitUs: how long the SUB may take to be ready and to arm.
 * @return zero, or -EBUSY when it did not (nothing was clocked).
 */
int subLink_put(uint8_t b, unsigned waitUs);

/**
 * One byte from the SUB if it asks (SCRXD low): grant with SCTXD low, give
 * it time to load its transmitter, clock the byte in, SCTXD high.
 *
 * @param b: the byte.
 * @return zero, or -EAGAIN when the SUB does not ask.
 */
int subLink_get(uint8_t *b);

/**
 * @return true while the SUB asks to send (SCRXD low).
 */
bool subLink_asking();

/**
 * A whole frame, as the SUB application takes them (subSendLocked()).
 *
 * @return false if the SUB did not acknowledge.
 */
bool subLink_frame(const uint8_t *f, size_t n);

/**
 * Reset the SUB: SCRES low for ms, then released (the pull-up).
 */
void subLink_reset(unsigned ms);

/**
 * Ask the SUB application for its version (reg 0x1E bit 1) and read the
 * reply, all of it in one grant (SUB 0x51D0, Id5100Bus's subReceive()).
 *
 * @param buf: the reply, FC 00 <12 characters> ... FE.
 * @param max: its room.
 * @return the reply's length, 0 when the SUB did not answer.
 */
size_t subLink_hello(uint8_t *buf, size_t max);

/**
 * Timing knobs for the bench: the wait after a grant before the first
 * clock (0: the default, 100 us), a gap before each byte to the SUB (0:
 * none; the stock relay's bytes come ~260 us apart, at 38400 baud), and
 * the port reads after SCSCK falls before a bit from the SUB is read
 * (negative: the default, 1; sub_bits.hpp).
 */
void subLink_setTiming(unsigned grantUs, unsigned gapUs, int sampleReads);

/**
 * Record each byte to and from the SUB, each frame and reset, with the
 * port H levels after them and, for a byte sent, how long SCACK took to
 * read high and then low (160 events; on starts a new trace).
 */
void subLink_trace(bool on);

/** A mark in the trace (a handshake step starting). */
void subLink_mark(uint8_t what);

/** Events in the trace. */
size_t subLink_traceCount();

/** One event as a console line. */
void subLink_traceLine(size_t i, char *out, size_t n);

/**
 * The link for sub_update.c: put waits up to 10 ms, the clock is getTick().
 */
extern const struct subUpdIo subLinkIo;

#ifdef __cplusplus
}
#endif

#endif /* ID5100_SUB_LINK_H */
