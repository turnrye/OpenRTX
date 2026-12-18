/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The DSP as the symbol modem of the modes of the modem engine (DMR, P25,
 * D-STAR): its OP_PHY_RX messages as the received symbols of
 * interfaces/symbolmodem.h, and the symbols to transmit as OP_PHY_TX
 * frames (dsp_proto.h). Message contents and the receive queue only,
 * no I/O: dsp_host.c moves them, so the host tests run this as it is.
 */
#ifndef ID5100_DSP_PHY_H
#define ID5100_DSP_PHY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "interfaces/symbolmodem.h"
#include "dsp_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/** OP_PHY_RX messages held for the rtx thread: 160 ms of D-STAR frames */
#define DSPPHY_RX_SLOTS 8u

/** Longest OP_PHY_RX payload */
#define DSPPHY_RX_PAYLOAD (PHR_SYMBOLS + PHR_MAX_SYMBOLS)

/** Symbols per OP_PHY_TX frame at most: LEN counts to 0xFE */
#define DSPPHY_TX_CHUNK 192u

/** Longest OP_PHY_TX frame on the wire: LEN, OP, header, bits, 0xFF */
#define DSPPHY_TX_FRAME_MAX (2u + PHT_BITS + (DSPPHY_TX_CHUNK / 4u) + 1u)

/**
 * Symbols of a DMR slot, a message of the DSP's: the CACH's 12 and a burst's
 * 132. The DSP sends no message for a slot that carries nothing (the other
 * timeslot of a direct-mode call): the queue puts its symbols back.
 */
#define DSPPHY_DMR_SLOT 144u

/** A lock lasts this long without symbols */
#define DSPPHY_LOCK_TIMEOUT_MS 250u

/**
 * Mean distance from the nearest level, in soft units, at which a symbol
 * is erased: halfway between two levels, a third of the outer one.
 */
#define DSPPHY_QUALITY_NOISE (RX_SOFT_OUTER / 3)

/**
 * The DSP's physical layer for a stream of the modem engine.
 *
 * @param format: the stream, as the engine states it.
 * @return MODE_DMR, MODE_P25 or MODE_DSTAR, or 0 if the DSP has no
 * physical layer for it.
 */
uint8_t dspPhy_modeOf(const struct symbolFormat *format);

/**
 * Fill the fields of a stream format a symbol source states: the DSP's
 * soft values, levels it keeps, the lock time-out.
 *
 * @param format: the stream.
 */
void dspPhy_sourceFormat(struct symbolFormat *format);

/**
 * The receive queue of a band and a mode: OP_PHY_RX payloads go in from
 * the link's interrupt, the rtx thread takes them out as soft symbols.
 * One writer and one reader; 8-bit indices, atomic on the RX610.
 */
struct dspPhyRx {
    uint8_t data[DSPPHY_RX_SLOTS][DSPPHY_RX_PAYLOAD]; ///< Payloads queued
    uint8_t len[DSPPHY_RX_SLOTS];                     ///< Their lengths
    volatile uint8_t head;                            ///< Next slot written
    volatile uint8_t tail;                            ///< Slot being read
    volatile uint8_t mode;                            ///< MODE_* taken, 0 none
    volatile uint8_t band;                            ///< Band taken: 0 A, 1 B
    uint8_t offset;          ///< Symbols of the tail slot already read
    uint8_t seq;             ///< Last sequence number read
    bool seqValid;           ///< seq holds one
    bool endPending;         ///< A lock ended: a break goes out next
    volatile uint16_t drops; ///< Messages dropped, the queue full
    uint16_t gaps;           ///< Messages lost on the link, by their numbers
    uint16_t messages;       ///< Messages read
    uint16_t locks;          ///< Locks started (PHF_BREAK)
    uint8_t lastKind;        ///< PHK_* of the last syncword read
    uint8_t lastQuality;     ///< Quality of the last message read
    uint8_t slot;            ///< DMR: slot parity of the last message read
    bool slotValid;          ///< slot holds one, in this lock
    uint8_t fill;            ///< DMR: blank symbols still to give, a slot
    bool slotSeen;           ///< DMR: the tail message's parity is taken
    uint16_t slotsFilled;    ///< DMR: slots the DSP left out, put back
};

/**
 * Empty the queue and take the messages of one mode and band from now on.
 *
 * @param rx: the queue.
 * @param mode: MODE_*, 0 to take none.
 * @param band: 0 band A, 1 band B.
 */
void dspPhy_rxReset(struct dspPhyRx *rx, uint8_t mode, uint8_t band);

/**
 * Queue an OP_PHY_RX payload, if it is of the mode and band taken and a
 * slot is free. Interrupt context.
 *
 * @param rx: the queue.
 * @param payload: the payload, after the opcode.
 * @param len: its length.
 * @return true if queued.
 */
bool dspPhy_rxPush(struct dspPhyRx *rx, const uint8_t *payload, size_t len);

/**
 * Take received symbols out of the queue, as the modem engine reads them:
 * a broken stream flags its first symbol, a lock ended adds an empty
 * symbol with the break flag, a message carrying no symbols is skipped.
 *
 * @param rx: the queue.
 * @param out: where the symbols go.
 * @param max: room in symbols.
 * @return the number of symbols taken, zero if none are queued.
 */
size_t dspPhy_rxTake(struct dspPhyRx *rx, struct softSymbol *out, size_t max);

/**
 * Build an OP_PHY_TX frame, ready for the wire.
 *
 * @param out: room for DSPPHY_TX_FRAME_MAX bytes.
 * @param mode: MODE_* of the stream.
 * @param seq: its sequence number, +1 per frame.
 * @param bits: the symbols, packed as symbol_sink_ops.write() gets them.
 * @param count: symbols, 1 to DSPPHY_TX_CHUNK.
 * @param levels: 2 or 4.
 * @return the frame's length, zero if count or levels is out of range.
 */
size_t dspPhy_buildTx(uint8_t *out, uint8_t mode, uint8_t seq,
                      const uint8_t *bits, size_t count, uint8_t levels);

/**
 * Build an OP_PHY_TX frame of carrier (PHT_CARRIER): symbols of no
 * deviation, in line with the others.
 *
 * @param out: room for DSPPHY_TX_FRAME_MAX bytes.
 * @param mode: MODE_* of the stream.
 * @param seq: its sequence number, +1 per frame.
 * @param count: symbols, 1 to DSPPHY_TX_CHUNK.
 * @return the frame's length, zero if count is out of range.
 */
size_t dspPhy_buildCarrier(uint8_t *out, uint8_t mode, uint8_t seq,
                           size_t count);

/**
 * Build a DMR burst's OP_PHY_TX frame (PHT_SLOT, protocol 0.9): the DSP
 * places it at the next slot of its TX schedule, carrier up to it.
 *
 * @param out: room for DSPPHY_TX_FRAME_MAX bytes.
 * @param mode: MODE_DMR.
 * @param seq: its sequence number, +1 per frame.
 * @param bits: the symbols, two bits each.
 * @param count: symbols, 1 to DSPPHY_TX_CHUNK.
 * @return the frame's length, zero if count is out of range.
 */
size_t dspPhy_buildSlot(uint8_t *out, uint8_t mode, uint8_t seq,
                        const uint8_t *bits, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_DSP_PHY_H */
