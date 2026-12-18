/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 SUB CPU: its end of the "SUB line" (sub-cpu-study.md 6.1). The
 * main clocks duplex bursts of SUB_LINE_BURST bytes on the stock wires,
 * framed by SCTRG and SCACK as the stock frames are; the bytes are rtxlink
 * frames, padded with 0x00. Between bursts the SUB holds its TXD (the main's
 * SCRXD) low while it has bytes queued.
 *
 * This is the hardware-free part: the queue, the block offered for the
 * next burst and what a finished burst commits. The firmware moves the
 * block with the SCI and the DTC, the host simulation over a socket.
 */
#ifndef SUB_LINE_H
#define SUB_LINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SUB_LINE_BURST 32  ///< Bytes of every burst, both ways
#define SUB_LINE_QUEUE 256 ///< Bytes queued to the main

struct subLine {
    uint8_t q[SUB_LINE_QUEUE];     ///< Ring of bytes to the main
    uint8_t tx[2][SUB_LINE_BURST]; ///< Blocks: offered, and being built
    uint8_t rx[SUB_LINE_BURST];    ///< Block of the last burst
    uint8_t take[2];               ///< Queued bytes each block carries
    uint16_t head;                 ///< First queued byte
    uint16_t count;                ///< Bytes queued
    volatile uint8_t cur;          ///< Block offered for the next burst
    uint8_t armed;                 ///< Block the last burst sent
    bool dirty;                    ///< The queue moved since the offer
};

void subLine_init(struct subLine *l);

/**
 * Queue bytes to the main, all or none.
 *
 * @return false if they do not fit.
 */
bool subLine_write(struct subLine *l, const uint8_t *buf, size_t len);

/**
 * Build a block from the queue's head and offer it for the next burst, in
 * place of the one offered: the block a burst already armed is left alone.
 * Not while a burst runs (then the next offer, after it, is the right one).
 */
void subLine_offer(struct subLine *l);

/** @return true if the queue moved since the last offer. */
static inline bool subLine_stale(const struct subLine *l)
{
    return l->dirty;
}

/**
 * A burst starts: take the block offered. From the burst's start, an
 * interrupt on the firmware.
 *
 * @return the block to send, SUB_LINE_BURST bytes.
 */
static inline const uint8_t *subLine_arm(struct subLine *l)
{
    l->armed = l->cur;
    return l->tx[l->armed];
}

/**
 * A burst ended: what the block it sent carried leaves the queue if the
 * main clocked it whole; a short or broken burst leaves the queue as it was,
 * and the bytes go again. Either way the next block must be offered.
 *
 * @param rxLen: bytes the main clocked.
 * @param error: the receiver failed.
 * @return true if it was a whole burst.
 */
bool subLine_done(struct subLine *l, size_t rxLen, bool error);

/** @return true while bytes wait for the main: TXD held low. */
static inline bool subLine_attention(const struct subLine *l)
{
    return l->count != 0;
}

/**
 * Whether a burst carried the stock "enter the loader" frame, FB 02 FE, on
 * its own or followed by padding only. Stock MAINs and Icom's updater send
 * it before an update (sub-cpu-study.md 1.3).
 */
bool subLine_isLoaderFrame(const uint8_t *rx, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* SUB_LINE_H */
