/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The M17 messages of the id5100-dsp link (dsp_proto.h): the received
 * frames the DSP sends as OP_RX_SYMBOLS and the symbols it takes to
 * transmit as OP_TX_SYMBOLS. Message contents only, no I/O: dsp_host.c
 * moves them.
 */
#ifndef ID5100_DSP_M17_H
#define ID5100_DSP_M17_H

#include <stddef.h>
#include <stdint.h>
#include "interfaces/m17modem.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Longest OP_TX_SYMBOLS frame on the wire: LEN, OP, seq, count, 64 bytes
 *  of symbols, the 0xFF terminator. */
#define DSPM17_TX_FRAME_MAX 69

/**
 * Read an OP_RX_SYMBOLS payload.
 *
 * @param payload: the payload, after the opcode.
 * @param len: its length.
 * @param frame: filled with the frame.
 * @param band: set to the band it was received on, 0 for A.
 * @param seq: set to its sequence number.
 * @return zero on success, -EINVAL if the payload is not a valid message.
 */
int dspM17_parseRx(const uint8_t *payload, size_t len,
                   struct m17ModemFrame *frame, uint8_t *band, uint8_t *seq);

/**
 * Build an OP_TX_SYMBOLS frame, framing included.
 *
 * @param out: room for DSPM17_TX_FRAME_MAX bytes.
 * @param seq: sequence number.
 * @param dibits: the symbols, four per byte, first in bits 7-6.
 * @param nsym: number of symbols, 1 to 255.
 * @return the length of the frame, or 0 if nsym is out of range.
 */
size_t dspM17_buildTx(uint8_t *out, uint8_t seq, const uint8_t *dibits,
                      size_t nsym);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_DSP_M17_H */
