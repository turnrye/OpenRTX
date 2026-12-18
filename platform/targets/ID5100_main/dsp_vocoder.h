/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Voice codecs on the C5517 DSP, over the link (dsp_proto.h opcodes
 * 0x80-0x8F; the id5100-dsp firmware's docs/vocoder.md): the codec runs on
 * the DSP, PCM and coded frames cross the link. D-STAR's AMBE there is the
 * owner's own Icom vocoder, which the firmware loads from the upper half of
 * the DSP's boot flash when the owner has put it there.
 */
#ifndef ID5100_DSP_VOCODER_H
#define ID5100_DSP_VOCODER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "core/vocoder.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The D-STAR vocoder on the DSP: AMBE 3600x2400, frames of 9 bytes in the
 * D-STAR voice field's byte order (the same as dstar_vocoder_ambe's), both
 * directions. init() fails with -ENODEV without the id5100-dsp firmware,
 * -ENOTSUP before its vocoder, and -ENOENT when its overlay is not loaded.
 */
extern const struct vocoder_ops dsp_vocoder_ambe;

/**
 * P25's vocoder on the DSP: IMBE 4400, imbe_embedded at the pin of the P25
 * line's imbe_ops, with the same 11-byte frames (the 88-bit prioritised
 * info stream), both directions, on any unit. init() fails with -ENODEV
 * without the id5100-dsp firmware and -ENOTSUP before its vocoder.
 */
extern const struct vocoder_ops dsp_vocoder_imbe;

/**
 * DMR's AMBE+2 on the DSP (codec 3, id5100-dsp dmr-vocoder): no overlay
 * needed; 9-byte frames, the 72 bits on air as DMR_CODEC_FRAME_BYTES.
 */
extern const struct vocoder_ops dsp_vocoder_ambe2;

/**
 * M17's Codec 2 3200 on the DSP (codec 4): codec2-fixed-point, the overlay
 * the firmware loads from its boot flash at 0x50000 (id5100-dsp
 * docs/vocoder.md, "Codec 2"), 8-byte frames, both directions, the routes
 * as IMBE's. init() fails with -ENODEV without the id5100-dsp firmware,
 * -ENOTSUP before codec 4, and -ENOENT when the overlay is missing or stale
 * (the main's own Codec 2 then runs: audio_codec.c).
 */
extern const struct vocoder_ops dsp_vocoder_codec2;

/** The DSP's Codec 2 overlay, as dspVoc_codec2() reads it. */
enum dspVocC2 {
    DSPVOC_C2_NOFW = 0, ///< no id5100-dsp firmware, or no reply
    DSPVOC_C2_NOCODEC,  ///< a firmware without codec 4
    DSPVOC_C2_OK,       ///< loaded or loadable (VOC_C2_READY, _IDLE)
    DSPVOC_C2_MISSING,  ///< nothing at flash 0x50000 (VOC_C2_NONE)
    DSPVOC_C2_STALE,    ///< another ABI, a bad header, a bad CRC
    DSPVOC_C2_WAIT,     ///< the DSP has not read it yet: ask again
};

/**
 * What the DSP says of its Codec 2 overlay (OP_VOC_STATUS, VST_C2).
 *
 * @param state: set to the VOC_C2_* byte (0 without one).
 * @param crc: set to the blob's body CRC-32 (VST_C2_CRC, 0 without one).
 * @return DSPVOC_C2_*.
 */
enum dspVocC2 dspVoc_codec2(uint8_t *state, uint32_t *crc);

/**
 * Ask for the vocoder's status (OP_VOC_STATUS).
 *
 * @param vst: VST_LEN bytes, filled in.
 * @return VST_LEN; -ENODEV without the id5100-dsp firmware, -ENOTSUP
 * without its vocoder, -EIO if the link stayed busy, -ETIMEDOUT.
 */
int dspVoc_status(uint8_t *vst);

/**
 * Set the codec up (OP_VOC_CFG): resets both directions.
 *
 * @param codec: VOC_CODEC_*.
 * @param flags: VOC_CF_*.
 * @param vst: VST_LEN bytes for the status it answers with, or NULL.
 * @return 0; -EINVAL if the DSP refused it (NAK), and as dspVoc_status().
 */
int dspVoc_config(uint8_t codec, uint8_t flags, uint8_t *vst);

/**
 * Encode 20 ms: two OP_VOC_ENC halves, one OP_VOC_BITS back.
 *
 * @param pcm: 160 samples at 8 kHz.
 * @param frame: room for 11 bytes.
 * @param len: set to the frame's length (AMBE 9, or 6 with VOC_CF_RAW;
 * IMBE 11).
 * @return 0, or as dspVoc_config().
 */
int dspVoc_encode(const int16_t *pcm, uint8_t *frame, uint8_t *len);

/**
 * Decode 20 ms: one OP_VOC_DEC, two OP_VOC_PCM halves back.
 *
 * @param frame: the frame.
 * @param len: its length, AMBE 9 (6 with VOC_CF_RAW), IMBE 11.
 * @param pcm: 160 samples at 8 kHz, filled in.
 * @return 0, or as dspVoc_config().
 */
int dspVoc_decode(const uint8_t *frame, uint8_t len, int16_t *pcm);

/**
 * Run the vocoder's self-test (OP_VOC_SELFTEST).
 *
 * @param frames: frames per test, 5 or more (0: the DSP's 25).
 * @param buf: room for the report.
 * @param size: VSLT_LEN for all of it.
 * @return the report's length, or as dspVoc_status().
 */
int dspVoc_selftest(uint8_t frames, uint8_t *buf, uint8_t size);

/**
 * One codec's self-test (OP_VOC_SELFTEST [frames][codec]), VS2_*.
 * @param frames: tone frames (5..255; 25 gives the reference hashes).
 * @param codec: VOC_CODEC_AMBE2.
 * @param buf: the report.
 * @param size: its room.
 * @return the report's length, or as dspVoc_status().
 */
int dspVoc_selftest2(uint8_t frames, uint8_t codec, uint8_t *buf, uint8_t size);

/**
 * One OP_VOC_FLASH command: the DSP erases, programs or checks its boot
 * flash's upper half (0x40000-0x7FFFF, the overlay's; it refuses any other
 * address), where the owner's vocoder overlay goes.
 *
 * @param cmd: VFL_ERASE (the 64 KB block at addr, about 1 s), VFL_WRITE
 * (n bytes at addr, inside a 256-byte page) or VFL_CRC (len bytes from addr).
 * @param addr: flash address.
 * @param data: VFL_WRITE's bytes.
 * @param n: their count, 1..128 (0 otherwise).
 * @param len: VFL_CRC's length.
 * @param result: set to VFL_OK or the VFL_* failure.
 * @param sr: set to the flash's status register before the write.
 * @param crc: set to VFL_CRC's CRC-32 (zlib).
 * @return 0, or as dspVoc_config() (-EINVAL: an address outside the half).
 */
int dspVoc_flash(uint8_t cmd, uint32_t addr, const uint8_t *data, uint8_t n,
                 uint32_t len, uint8_t *result, uint8_t *sr, uint32_t *crc);

/**
 * Have the DSP read its overlay from flash again (OP_VOC_LOAD).
 *
 * @param vst: VST_LEN bytes for the status it answers with.
 * @return 0, or as dspVoc_config().
 */
int dspVoc_load(uint8_t *vst);

/** Counters of the exchanges since boot, for the console. */
struct dspVocDiag {
    uint32_t replies;    ///< vocoder replies received
    uint16_t unexpected; ///< of those, none was waiting for
    uint16_t badReplies; ///< replies of the wrong shape
    uint16_t naks;       ///< NAKs of vocoder commands
    uint16_t timeouts;   ///< exchanges that got no reply in time
    uint16_t sendFails;  ///< frames the link did not take
    uint16_t micDrops;   ///< frames the DSP sent by itself, queue full
    uint8_t lastOp;      ///< the latest reply's opcode
    uint8_t lastLen;     ///< and its payload's length
    uint16_t routes;     ///< routes started (routeStart() taken)
    uint16_t routeFails; ///< routes refused: none before 0.7, or failed
    int16_t routeErr;    ///< the last refusal's error
    uint8_t routeFlags;  ///< VOC_CF_* of the route in force, 0 none
    uint32_t played;     ///< frames sent to play on the DSP's speaker
    uint32_t playFails;  ///< of those, the link did not take
    uint32_t recorded;   ///< frames the DSP encoded from the mic, taken
};

/**
 * Take a frame the DSP encoded from the mic by itself: the mic route of
 * id5100-dsp's vocoder-voice (VOC_CF_MIC), which sends OP_VOC_BITS every
 * 20 ms with no request. Eight are kept.
 *
 * @param frame: room for 11 bytes.
 * @param len: set to its length.
 * @return 0, or -EAGAIN when none is waiting.
 */
int dspVoc_micFrame(uint8_t *frame, uint8_t *len);

/**
 * Read the counters.
 *
 * @param out: filled in.
 */
void dspVoc_diag(struct dspVocDiag *out);

/** A vocoder frame on the link, for dspVoc_trace(). */
struct dspVocTrace {
    uint32_t ms; ///< getTick() when it went or came
    uint8_t dir; ///< DSPVOC_TRACE_*
    uint8_t op;  ///< opcode
    uint8_t len; ///< payload bytes
    uint8_t b0;  ///< its first two bytes (OP_VOC_CFG: codec, flags)
    uint8_t b1;
};

#define DSPVOC_TRACE_TX 0      ///< sent to the DSP
#define DSPVOC_TRACE_TX_FAIL 1 ///< the link did not take it
#define DSPVOC_TRACE_RX 2      ///< a reply, or a frame the DSP sent itself
#define DSPVOC_TRACE_NAK 3     ///< a NAK of a vocoder command (b0: reason)

/**
 * Get the last vocoder frames on the link, oldest first.
 *
 * @param out: room for max entries.
 * @param max: entries wanted.
 * @return entries filled, at most 32.
 */
size_t dspVoc_trace(struct dspVocTrace *out, size_t max);

/**
 * @return the band whose speaker a route plays the decoded speech on (0 A,
 * 1 B), -1 with no such route: what the speaker switches follow.
 */
int dspVoc_routedSpeaker(void);

/**
 * Tests: put the route in the state routeStart() leaves a speaker route in
 * (VOC_CF_SPEAKER on a band), or clear it, with no DSP: the speaker's gate
 * as a codec 4 (Codec 2), AMBE, IMBE or AMBE+2 route plays.
 *
 * @param on: true for the route playing.
 * @param band: its band, 0 A, 1 B.
 */
void dspVoc_testRoute(bool on, uint8_t band);

/**
 * A vocoder reply (OP_VOC_STATUS..0x8F) from the link's receive interrupt.
 *
 * @param op: its opcode.
 * @param p: its payload.
 * @param n: the payload's length.
 */
void dspVoc_rxIsr(uint8_t op, const uint8_t *p, uint8_t n);

/**
 * A NAK of a vocoder command, from the link's receive interrupt.
 *
 * @param op: the command refused.
 * @param reason: NAK_*.
 */
void dspVoc_nakIsr(uint8_t op, uint8_t reason);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_DSP_VOCODER_H */
