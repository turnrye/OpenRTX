/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Writing the SUB CPU's application area (H8S, flash 0x4000-0x17FFF)
 * through Icom's boot block loader, with OpenRTX's own RAM flasher
 * (sub_flasher/). The main unit speaks the loader's handshake itself
 * ("ICOM3484S", the key, the generation code, the version, the length),
 * uploads the flasher scrambled as the loader expects, and then programs
 * pages through the flasher, the signature page last, with CRC-32 checks
 * before and after it. Everything is in sub_update.md.
 *
 * What this module can send:
 * - to the loader, the handshake and the flasher image whose length and
 *   CRC-32 match sub_flasher_blob.h; never Icom's RAM flasher, so never one
 *   of its compare (08) frames, the frames that can erase the boot block;
 * - to the flasher, HELLO, CRC and PROGRAM, and every PROGRAM through one
 *   gate (sendProgram in sub_update.c): a page inside 0x4000-0x17EFF in
 *   ascending order while writing, 0x17F00 (the signature) only after the
 *   rest of the area read back with the right CRC-32.
 *
 * Portable: the link is behind subUpdIo, so the host tests run it against
 * a model of Icom's loader and of the flasher.
 */
#ifndef ID5100_SUB_UPDATE_H
#define ID5100_SUB_UPDATE_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "sub_flasher/sub_flasher_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The application area, the only flash written. */
#define SUBUPD_APP_START SUBF_APP_START
#define SUBUPD_APP_END SUBF_APP_END
#define SUBUPD_APP_LEN (SUBF_APP_END - SUBF_APP_START)
#define SUBUPD_SIG_PAGE SUBF_SIG_PAGE
/** The boot block's app-valid signature and the vector table pointer. */
#define SUBUPD_SIG_ADDR 0x17FF0u
#define SUBUPD_VECT_PTR 0x17FFCu

/** The SUB application's frame that enters the loader (0x47D8). */
#define SUBUPD_ENTER_FRAME { 0xFB, 0x02, 0xFE }

/** Where a session is. */
enum subUpdState {
    SUBUPD_IDLE = 0,  ///< No session
    SUBUPD_ERASING,   ///< Flasher uploaded; the loader erasing 0x4000-0x17FFF
    SUBUPD_WRITING,   ///< The flasher answered: image lines are taken
    SUBUPD_CHECKBODY, ///< Asked for the CRC of 0x4000-0x17EFF
    SUBUPD_CHECKALL,  ///< Signature written, asked for the CRC of the area
    SUBUPD_DONE,      ///< The area holds the image
    SUBUPD_FAILED,    ///< Stopped; the SUB stays in the loader (no signature)
};

/** The step of the loader's handshake a failure happened at. */
enum subUpdStep {
    SUBUPD_STEP_NONE = 0,
    SUBUPD_STEP_SYNC,    ///< "ICOM3484S": no 55
    SUBUPD_STEP_ZERO,    ///< 00: no 00
    SUBUPD_STEP_KEY,     ///< the key byte: not its complement
    SUBUPD_STEP_CODE,    ///< the generation code: refused (FF, ERROR)
    SUBUPD_STEP_VERSION, ///< the version: refused (FF, ERROR)
    SUBUPD_STEP_LENGTH,  ///< the length: not echoed
    SUBUPD_STEP_UPLOAD,  ///< a byte of the flasher not taken
    SUBUPD_STEP_ERASE,   ///< no AA after the erase (FF, ERROR or nothing)
    SUBUPD_STEP_HELLO,   ///< the flasher did not answer its HELLO
};

/**
 * The link to the SUB, one byte at a time over the per-byte handshake.
 */
struct subUpdIo {
    /**
     * Send one byte.
     *
     * @return zero, or negative when the SUB did not take it.
     */
    int (*put)(void *ctx, uint8_t b);
    /**
     * Take one byte if the SUB offers one.
     *
     * @return zero with a byte, -EAGAIN when none waits, other negative
     * values on a link error.
     */
    int (*get)(void *ctx, uint8_t *b);
    /** @return a millisecond clock. */
    uint32_t (*ms)(void *ctx);
    void *ctx; ///< Passed to each
    /** A handshake step starts (enum subUpdStep), for a trace; may be NULL. */
    void (*mark)(void *ctx, uint8_t step);
};

/**
 * A session: one application image into the SUB's flash.
 */
struct subUpd {
    uint32_t crcWant;        ///< CRC-32 of 0x4000-0x17FFF, from the sender
    uint32_t crcRun;         ///< Of what was taken so far, gaps as 0xFF
    uint32_t crcBody;        ///< Of 0x4000-0x17EFF, once the stream passed it
    uint32_t next;           ///< Address of the next byte to take
    uint32_t written;        ///< The gate's next allowed page
    uint32_t deadline;
    uint32_t pages;          ///< Pages programmed
    uint32_t got;            ///< A CRC the flasher reported (ERR VERIFY)
    uint8_t page[SUBF_PAGE]; ///< The page being filled
    uint8_t sig[SUBF_PAGE];  ///< The signature page, held back
    uint8_t rx[16];          ///< A reply coming in
    uint8_t rxLen;
    uint8_t state;           ///< enum subUpdState
    uint8_t step;            ///< enum subUpdStep, after a handshake failure
    uint8_t status;          ///< The flasher's last status (SUBF_*)
    uint8_t hello[6];        ///< The flasher's HELLO data
    int16_t lastRx; ///< The last handshake byte from the loader, -1 none
};

/** Timeouts, ms. */
#define SUBUPD_REPLY_MS 300u   ///< a handshake reply, a HELLO, a PROGRAM
#define SUBUPD_ERASE_MS 20000u ///< the loader's erase of three blocks
#define SUBUPD_CRC_MS 10000u   ///< a CRC over the whole area

/**
 * CRC-32 (zlib's), continued.
 */
uint32_t subUpd_crc32(uint32_t crc, const uint8_t *p, size_t n);

/**
 * The CRC-16/CCITT-FALSE of the flasher's frames.
 */
uint16_t subUpd_crc16(uint16_t crc, const uint8_t *p, size_t n);

/**
 * Open a session.
 *
 * @param u: the session.
 * @param crc: CRC-32 of the whole area 0x4000-0x17FFF as it will be.
 */
void subUpd_open(struct subUpd *u, uint32_t crc);

/**
 * Icom's loader is waiting (the SUB was sent FB 02 FE, or has no
 * application): run its handshake and upload the flasher. The loader then
 * erases 0x4000-0x17FFF; subUpd_poll() waits for it.
 *
 * @param u: the session, open.
 * @param io: the link.
 * @param prog: the flasher image; checked against sub_flasher_blob.h.
 * @param len: its length.
 * @return zero; -EPERM in another state, -EINVAL for an image that is not
 * the flasher, -EIO with u->step set when the loader did not follow.
 */
int subUpd_upload(struct subUpd *u, const struct subUpdIo *io,
                  const uint8_t *prog, size_t len);

/**
 * Icom's loader is waiting: run its handshake up to the length's echo and
 * stop there, sending no program. Nothing is erased (the loader erases
 * after the last byte of the program); the loader is left waiting for it,
 * so the caller resets the SUB (SCRES), which boots the application again.
 * The bench's check of the link and the loader before a real session.
 *
 * @param u: the session, open.
 * @param io: the link.
 * @return zero; -EPERM in another state, -EIO with u->step set.
 */
int subUpd_probe(struct subUpd *u, const struct subUpdIo *io);

/**
 * The scrambled form of a RAM program as the loader takes it (exposed for
 * the tests and the PC side): b ^ (prev + counter), prev starting at
 * key ^ code and then the previous plain byte, counter at 0x54.
 */
void subUpd_scramble(uint8_t key, uint8_t code, const uint8_t *in, uint8_t *out,
                     size_t n);

/**
 * Take the next image bytes. Addresses go up; a gap is 0xFF (erased).
 * Whole pages go to the flasher at once, except the signature page.
 *
 * @param u: the session, writing.
 * @param io: the link.
 * @param addr: address of data[0], at least the last one taken plus its
 * length, inside 0x4000-0x17FFF.
 * @param data: bytes.
 * @param n: count.
 * @return zero; -EPERM in another state, -EINVAL below what was taken or
 * outside the area (the session as it was), -EIO when the flasher refused
 * or did not answer (the session has failed).
 */
int subUpd_write(struct subUpd *u, const struct subUpdIo *io, uint32_t addr,
                 const uint8_t *data, size_t n);

/**
 * The image is all in: check its CRC-32 and its signature, then ask the
 * flasher for the CRC of everything but the signature page.
 *
 * @return zero (subUpd_poll() goes on); -EPERM in another state; failing
 * the session: -EBADMSG for a CRC that differs, -ENOEXEC for an image
 * without "Icom Inc" at 0x17FF0 and 0x4000 at 0x17FFC, -EIO on the link.
 */
int subUpd_finish(struct subUpd *u, const struct subUpdIo *io);

/**
 * The session's waits: the erase and the flasher's HELLO, then the two
 * CRC checks and the signature between them. Never blocks for long.
 *
 * @return 1 while waiting, zero once a step completed (see u->state),
 * negative when the session failed: -ETIMEDOUT, -EIO (u->step), -EFAULT
 * (a CRC that differs: u->got), -EPERM when there is nothing to wait for.
 */
int subUpd_poll(struct subUpd *u, const struct subUpdIo *io);

/**
 * Give up. The signature is not written unless the session was done: the
 * SUB stays in Icom's loader after a reset and takes a new session.
 */
void subUpd_abort(struct subUpd *u);

/**
 * Check an application image before a session: the area's 0x14000 bytes
 * (from 0x4000), with the signature, the vector table pointer at 0x4000
 * and a reset vector inside the area.
 *
 * @return zero, or -ENOEXEC.
 */
int subUpd_checkImage(const uint8_t *area, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_SUB_UPDATE_H */
