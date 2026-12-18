/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ID5100_DSP_AFSK_H
#define ID5100_DSP_AFSK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "dsp_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The id5100-dsp firmware's AFSK1200 packet modem (protocol 0.8, MODE_AFSK):
 * the messages, without the link. The DSP checks the FCS and sends each good
 * frame as OP_RX_FRAME, in parts when it is longer than one message holds;
 * dspAfsk_rxPush() puts the parts of a band back together from the RXI3
 * interrupt and dspAfsk_rxTake() hands the frames to the frame modem's
 * reader. OP_TX_FRAME messages go the other way, in parts too.
 */

/** Frames held for the reader: an APRS burst of a digipeated beacon or two */
#define DSPAFSK_RX_SLOTS 3u

/** Longest OP_TX_FRAME on the wire: LEN, OP, header, data, 0xFF */
#define DSPAFSK_TX_MSG_MAX (2u + TXF_DATA + TXF_MAX + 1u)

/** A frame put back together, or being. */
struct dspAfskFrame {
    uint16_t len;                 ///< Bytes so far
    uint8_t band;                 ///< 0 band A, 1 band B
    uint8_t level;                ///< RXL of the frame
    uint8_t data[AFSK_MAX_FRAME]; ///< AX.25, without the FCS
};

/** The frames received: written by the interrupt, read by one thread. */
struct dspAfskRx {
    struct dspAfskFrame open[2];                ///< Per band, being received
    bool opened[2];                             ///< open[b] holds a part
    struct dspAfskFrame slot[DSPAFSK_RX_SLOTS]; ///< Complete frames
    volatile uint8_t head;                      ///< Next slot written
    volatile uint8_t tail;                      ///< Next slot read
    uint8_t bands;                              ///< Bands kept, bit per band
    uint16_t frames[2];                         ///< Frames kept, per band
    uint16_t drops;                             ///< Frames lost: no slot
    uint16_t broken;                            ///< Parts out of order
};

/**
 * Empty the queue and keep the frames of these bands only.
 *
 * @param rx: the queue.
 * @param bands: bit 0 band A, bit 1 band B; 0 keeps nothing.
 */
void dspAfsk_rxReset(struct dspAfskRx *rx, uint8_t bands);

/**
 * Take an OP_RX_FRAME payload. Interrupt context.
 *
 * @param rx: the queue.
 * @param payload: the message's payload, RXF_* layout.
 * @param len: its length.
 * @return true if it completed a frame that was kept.
 */
bool dspAfsk_rxPush(struct dspAfskRx *rx, const uint8_t *payload, size_t len);

/**
 * Take the oldest complete frame.
 *
 * @param rx: the queue.
 * @param buf: where its bytes go.
 * @param size: room in buf.
 * @param band: set to its band, may be NULL.
 * @param level: set to its RXL, may be NULL.
 * @return its length, zero if there is none, -EMSGSIZE if it did not fit
 * (it is dropped).
 */
int dspAfsk_rxTake(struct dspAfskRx *rx, uint8_t *buf, size_t size,
                   uint8_t *band, uint8_t *level);

/**
 * Build the OP_TX_FRAME messages of a frame, as they go on the link: [LEN]
 * [OP][flags][txdelay][len][data][FF], one after the other.
 *
 * @param out: where the messages go.
 * @param size: room in out, at most DSPAFSK_TX_MSG_MAX per part.
 * @param frame: the AX.25 frame without its FCS.
 * @param len: its length, 1 to AFSK_MAX_FRAME.
 * @param txDelay10ms: flags before it, 10 ms units, 0 for the DSP's.
 * @return the bytes written, 0 for a bad length or too little room.
 */
size_t dspAfsk_buildTx(uint8_t *out, size_t size, const uint8_t *frame,
                       size_t len, uint8_t txDelay10ms);

/**
 * Length of the next message in a buffer dspAfsk_buildTx() filled.
 *
 * @param msg: a message's first byte, its LEN.
 * @return its bytes on the link.
 */
static inline size_t dspAfsk_msgLen(const uint8_t *msg)
{
    return (size_t)msg[0] + 1u;
}

#ifdef __cplusplus
}
#endif

#endif /* ID5100_DSP_AFSK_H */
