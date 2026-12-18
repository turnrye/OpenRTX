/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The M17 messages of the id5100-dsp link (dsp_proto.h): the received
 * frames the DSP sends as OP_RX_SYMBOLS and the symbols it takes to
 * transmit as OP_TX_SYMBOLS, and its OP_STATUS and OP_NAK replies. Message
 * contents only, no I/O: dsp_host.c moves them.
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
 * An OP_STATUS payload. The fields after capDrops came with protocol 0.3;
 * they read zero from an older DSP (extended false). flashCrc came with
 * 0.4 (flash false before).
 */
struct dspStatus {
    uint32_t mcbspFrames;  ///< PCM3008 frames since boot
    uint32_t i2s2Frames;   ///< SC-1445 frames since boot
    uint16_t i2s2Hz;       ///< Measured SC-1445 frame rate
    uint16_t overruns;     ///< Codec input overruns
    uint16_t underruns;    ///< Codec output underruns
    uint16_t linkErrors;   ///< Bad frames the DSP received
    uint16_t capDrops;     ///< Capture frames not sent
    uint16_t linkDrops;    ///< Bytes lost to the DSP's full receive ring
    uint16_t rxsDrops;     ///< OP_RX_SYMBOLS the DSP had no room to send
    uint16_t txsGaps;      ///< OP_TX_SYMBOLS sequence gaps
    uint16_t locks[2];     ///< M17 locks started, band A and B
    uint16_t verified[2];  ///< Of those, past probation
    uint16_t held[2];      ///< Held frames a new lock dropped
    uint16_t pol;          ///< PARAM_M17_POL in force
    uint32_t flashCrc;     ///< CRC-32 of boot flash 0x10000-0x3FFFB, with
                           ///< STF_FLASH_CRC in flags
    uint8_t major;         ///< Protocol version, major
    uint8_t minor;         ///< and its minor
    uint8_t mode;          ///< MODE_*
    uint8_t flags;         ///< STF_*
    bool extended;         ///< The 0.3 fields are there
    bool flash;            ///< The 0.4 field is there
    bool pcm;              ///< The 0.6 fields are there
    uint16_t pcmState;     ///< PCMS_* bits
    uint16_t pcmFill;      ///< 0x17 frames queued in the DSP
    uint32_t pcmFrames;    ///< 0x17 frames queued since boot
    uint16_t pcmDrops;     ///< 0x17 frames dropped: player off, ring full
    uint16_t pcmUnderruns; ///< The DSP's ring ran dry while playing
    uint16_t pcmGaps;      ///< 0x17 sequence gaps
    uint32_t micFrames;    ///< 0x18 frames sent
    uint16_t micDrops;     ///< 0x18 frames the DSP's link had no room for
};

/** Samples in an 0x17 / 0x18 frame: 10 ms at 8 kHz. */
#define DSPPCM_SAMPLES 80
/** An 0x17 frame on the wire: A5 17 id seqHi seqLo, 160 bytes, FF. */
#define DSPPCM_FRAME_LEN (5 + 2 * DSPPCM_SAMPLES + 1)
/** An 0x18 payload, after the opcode: flags id seqHi seqLo, 160 bytes. */
#define DSPPCM_MIC_PAYLOAD (4 + 2 * DSPPCM_SAMPLES)

/**
 * Samples waiting in a ring of any size whose indices run 0..size-1. (The
 * difference of the two indices taken modulo the size is wrong once the
 * head wraps, unless the size is a power of two: the voice FIFO's 640.)
 *
 * @param head: next write index.
 * @param tail: next read index.
 * @param size: slots in the ring.
 * @return slots in use, 0..size-1.
 */
static inline uint16_t dspPcm_ringUsed(uint16_t head, uint16_t tail,
                                       uint16_t size)
{
    return (uint16_t)((head >= tail) ? (head - tail) : (size - tail + head));
}

/**
 * Build an 0x17 frame, stock's shape (dsp-beep-playback.md 5.5): stream id
 * 0, the sequence big-endian, the samples little-endian.
 *
 * @param out: room for DSPPCM_FRAME_LEN bytes.
 * @param seq: the frame's sequence number.
 * @param samples: DSPPCM_SAMPLES samples at 8 kHz.
 * @return DSPPCM_FRAME_LEN.
 */
size_t dspPcm_build(uint8_t *out, uint16_t seq, const int16_t *samples);

/**
 * Read an 0x18 payload (the mic).
 *
 * @param payload: the payload, after the opcode.
 * @param len: its length.
 * @param samples: filled with DSPPCM_SAMPLES samples.
 * @param seq: set to its sequence number.
 * @return zero, -EINVAL if it is not DSPPCM_MIC_PAYLOAD bytes long.
 */
int dspPcm_parseMic(const uint8_t *payload, size_t len, int16_t *samples,
                    uint16_t *seq);

/**
 * Read an OP_STATUS payload.
 *
 * @param payload: the payload, after the opcode.
 * @param len: its length.
 * @param st: filled with the status.
 * @return zero on success, -EINVAL if it is too short.
 */
int dspM17_parseStatus(const uint8_t *payload, size_t len,
                       struct dspStatus *st);

/**
 * Read an OP_NAK payload.
 *
 * @param payload: the payload, after the opcode.
 * @param len: its length.
 * @param op: set to the opcode refused.
 * @param reason: set to the NAK_* reason.
 * @return zero on success, -EINVAL if it is not a NAK.
 */
int dspM17_parseNak(const uint8_t *payload, size_t len, uint8_t *op,
                    uint8_t *reason);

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
