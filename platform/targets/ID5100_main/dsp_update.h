/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Writing a new Image B into the C5517's boot flash (EN25Q40) through Icom's
 * Image A, the update loop the stock MAIN relays Icom's updater to. The
 * frames and every limit below come from Image A 1.11 (byte addresses in
 * dsp_update.md). Image A has no addressed write and no read-back: it
 * erases 0x10000-0x3FFFF on C1, then programs whatever 0A CF frames bring,
 * 8 bytes each, in order from 0x10000, with no upper limit of its own.
 * This module is the only code that builds those frames, and every one of
 * them passes one gate (sendCf in dsp_update.c), so it can never ask for
 * an erase or a write outside Image B's area, or the marker before the
 * image checked out. Portable: the link is behind dspUpdIo, so it runs in
 * the host tests against a model of Image A.
 */
#ifndef ID5100_DSP_UPDATE_H
#define ID5100_DSP_UPDATE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** First flash byte Image A writes: its write address after C1 (0xE4DE). */
#define DSPUPD_BASE 0x10000u
/** The "ICOM" marker: Image A boots Image B only with it (0xE3CE). */
#define DSPUPD_MARKER 0x3FFFCu
/** End of the area Image A erases (its sector table, entries 1-3). */
#define DSPUPD_END 0x40000u
/** Largest image: up to the marker. */
#define DSPUPD_MAX_IMAGE (DSPUPD_MARKER - DSPUPD_BASE)
/** Data bytes per CF frame (0xE36F) and the frame on the wire. */
#define DSPUPD_CF_DATA 8u
#define DSPUPD_CF_LEN (DSPUPD_CF_DATA + 3u)
/** Image A's reply opcodes: after its erase, after each CF. */
#define DSPUPD_ACK_ENTER 0xC1u
#define DSPUPD_ACK_CF 0xCEu

/** Where a session is. */
enum dspUpdState {
    DSPUPD_IDLE = 0, ///< No session
    DSPUPD_OPEN,     ///< Image checked in, C1 not answered yet
    DSPUPD_WRITING,  ///< Image A erased: image bytes go out
    DSPUPD_PADDING,  ///< Image complete and checked: fill, then the marker
    DSPUPD_DONE,     ///< The marker went out: boot the new image
    DSPUPD_FAILED,   ///< Stopped before the marker; Image A stays reachable
};

/**
 * The link to Image A.
 */
struct dspUpdIo {
    /**
     * Send one frame and wait for Image A's two-byte reply.
     *
     * @param ctx: the ctx below.
     * @param frame: the frame, [LEN]..[FF].
     * @param len: its length.
     * @return zero once 02 CE FF came back, negative on a timeout or error.
     */
    int (*cf)(void *ctx, const uint8_t *frame, size_t len);
    void *ctx; ///< Passed to cf
};

/**
 * A session: one image into the flash.
 */
struct dspUpd {
    uint32_t len;      ///< Image length
    uint32_t crcWant;  ///< CRC-32 of the image, from the sender
    uint32_t crcImage; ///< CRC-32 of the image bytes received so far
    uint32_t next;     ///< Flash address of the next byte to take
    uint32_t sent;     ///< Flash address of the next CF frame
    uint8_t stage[DSPUPD_CF_DATA]; ///< Bytes waiting for a whole frame
    uint8_t staged;                ///< How many
    uint8_t state;                 ///< enum dspUpdState
};

/**
 * CRC-32 (zlib's), continued.
 *
 * @param crc: 0 to start, else the CRC of the bytes before.
 * @param p: bytes.
 * @param n: count.
 * @return the CRC so far.
 */
uint32_t dspUpd_crc32(uint32_t crc, const uint8_t *p, size_t n);

/**
 * The CRC-32 of flash 0x10000-0x3FFFB after an update with an image whose
 * CRC-32 is crc: the image, then 0xFF to the marker. The new image reports
 * the same over its own flash (ST_FLASH_CRC).
 *
 * @param len: image length.
 * @param crc: its CRC-32.
 * @return the CRC-32 of the area.
 */
uint32_t dspUpd_areaCrc(uint32_t len, uint32_t crc);

/**
 * Open a session for an image.
 *
 * @param u: the session.
 * @param len: image length, 1 to DSPUPD_MAX_IMAGE.
 * @param crc: its CRC-32.
 * @return zero, or -EINVAL for a length out of range.
 */
int dspUpd_open(struct dspUpd *u, uint32_t len, uint32_t crc);

/**
 * The frame that puts the DSP in Image A's update loop and has it erase
 * 0x10000-0x3FFFF: 04 C1 34 84 FF. Image A answers 02 C1 FF when done.
 *
 * @param out: five bytes.
 * @return its length.
 */
size_t dspUpd_enterFrame(uint8_t *out);

/**
 * Image A answered the C1: image bytes may go out.
 *
 * @param u: the session, open.
 * @return zero, or -EPERM in another state.
 */
int dspUpd_entered(struct dspUpd *u);

/**
 * Take the next bytes of the image; whole CF frames go out at once.
 *
 * @param u: the session, writing.
 * @param addr: flash address of data[0]: the next one, from DSPUPD_BASE.
 * @param data: bytes.
 * @param n: count, not past the image's length.
 * @param io: the link.
 * @return zero; -EPERM in another state, -EINVAL out of sequence or past
 * the image (both leave the session as it was), -EIO when Image A did not
 * answer (the session has failed).
 */
int dspUpd_write(struct dspUpd *u, uint32_t addr, const uint8_t *data, size_t n,
                 const struct dspUpdIo *io);

/**
 * The image is all in: check its length and CRC-32. On a match the
 * session goes on to the fill and the marker (dspUpd_pad()); otherwise it
 * fails, without the marker.
 *
 * @param u: the session, writing.
 * @return zero; -EPERM in another state, -EMSGSIZE for a short image,
 * -EBADMSG for a CRC that differs (both fail the session).
 */
int dspUpd_finish(struct dspUpd *u);

/**
 * Send up to max frames of the 0xFF fill, the last one with the marker.
 *
 * @param u: the session, padding.
 * @param io: the link.
 * @param max: frames to send now, at least 1.
 * @return 1 while there is more, zero once the marker went out, -EPERM in
 * another state, -EIO when Image A did not answer (the session has
 * failed; the marker is not written).
 */
int dspUpd_pad(struct dspUpd *u, const struct dspUpdIo *io, unsigned max);

/**
 * Give up: no marker. Image A stays in its update loop at the next cold
 * start and takes a new session.
 *
 * @param u: the session.
 */
void dspUpd_abort(struct dspUpd *u);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_DSP_UPDATE_H */
