/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <errno.h>
#include <string.h>
#include "sub_update.h"
#include "sub_flasher_blob.h"

/* The loader's model string, its accepted reply, and what follows */
static const char sync[9] = { 'I', 'C', 'O', 'M', '3', '4', '8', '4', 'S' };
#define LOADER_SYNC_ACK 0x55u
#define LOADER_OK 0xAAu
#define LOADER_REFUSED 0xFFu
/* Any key works; the code 'c' passes the generation and version checks
 * whatever the boot block's tag and the old application's version */
#define LOADER_KEY 0x5Au
#define LOADER_CODE 0x63u
static const char version[8] = { '0', '.', '0', '0', '-', '0', '0', '0' };

/* The boot block's test for an application (0x110E): 9 bytes at 0x17FF0 */
static const uint8_t signature[9] = { 'I', 'c', 'o', 'm', ' ',
                                      'I', 'n', 'c', 0 };

uint32_t subUpd_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }

    return ~crc;
}

uint16_t subUpd_crc16(uint16_t crc, const uint8_t *p, size_t n)
{
    while (n--) {
        crc ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
    }

    return crc;
}

void subUpd_scramble(uint8_t key, uint8_t code, const uint8_t *in,
                     uint8_t *out, size_t n)
{
    uint8_t prev = key ^ code;
    uint8_t counter = 0x54;

    for (size_t i = 0; i < n; i++) {
        const uint8_t b = in[i];
        out[i] = b ^ (uint8_t)(prev + counter);
        prev = b;
        counter++;
    }
}

int subUpd_checkImage(const uint8_t *area, size_t len)
{
    if (len != SUBUPD_APP_LEN)
        return -ENOEXEC;

    const uint8_t *sig = &area[SUBUPD_SIG_ADDR - SUBUPD_APP_START];
    const uint8_t *vp = &area[SUBUPD_VECT_PTR - SUBUPD_APP_START];
    const uint32_t table = ((uint32_t)vp[0] << 24) | ((uint32_t)vp[1] << 16)
                         | ((uint32_t)vp[2] << 8) | vp[3];
    const uint32_t reset = ((uint32_t)area[0] << 24)
                         | ((uint32_t)area[1] << 16)
                         | ((uint32_t)area[2] << 8) | area[3];
    if ((memcmp(sig, signature, sizeof(signature)) != 0)
        || (table != SUBUPD_APP_START) || (reset < SUBUPD_APP_START)
        || (reset >= SUBUPD_SIG_ADDR) || ((reset & 1u) != 0))
        return -ENOEXEC;

    return 0;
}

/** The session stops here; the signature was not written. */
static int fail(struct subUpd *u, int err)
{
    u->state = SUBUPD_FAILED;
    return err;
}

/** Wait for one byte up to ms. */
static int getWait(const struct subUpdIo *io, uint8_t *b, uint32_t ms);

/** A handshake step starts. */
static void step(struct subUpd *u, const struct subUpdIo *io, uint8_t s)
{
    u->step = s;
    if (io->mark)
        io->mark(io->ctx, s);
}

/** A handshake reply: kept for the report. */
static int reply(struct subUpd *u, const struct subUpdIo *io, uint8_t *b)
{
    const int ret = getWait(io, b, SUBUPD_REPLY_MS);
    if (ret == 0)
        u->lastRx = *b;
    return ret;
}

static int getWait(const struct subUpdIo *io, uint8_t *b, uint32_t ms)
{
    const uint32_t start = io->ms(io->ctx);
    for (;;) {
        const int ret = io->get(io->ctx, b);
        if (ret != -EAGAIN)
            return ret;
        if ((uint32_t)(io->ms(io->ctx) - start) > ms)
            return -ETIMEDOUT;
    }
}

static int putAll(const struct subUpdIo *io, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (io->put(io->ctx, p[i]) != 0)
            return -EIO;
    return 0;
}

/** One handshake byte and the reply the loader owes it. */
static int exchange(struct subUpd *u, const struct subUpdIo *io, uint8_t out,
                    uint8_t want)
{
    uint8_t b;
    if (io->put(io->ctx, out) != 0)
        return -EIO;
    if (reply(u, io, &b) != 0)
        return -EIO;
    return (b == want) ? 0 : -EIO;
}

/** The handshake up to the length's echo; the loader then waits for len
 *  bytes of program and erases nothing before the last one. */
static int handshake(struct subUpd *u, const struct subUpdIo *io, size_t len)
{
    uint8_t b;
    u->lastRx = -1;
    /* The loader matches a sliding window of 9 bytes (0x127C) */
    step(u, io, SUBUPD_STEP_SYNC);
    if ((putAll(io, (const uint8_t *)sync, sizeof(sync)) != 0)
        || (reply(u, io, &b) != 0) || (b != LOADER_SYNC_ACK))
        return fail(u, -EIO);

    /* 0x13EA: 00 echoed, the key complemented, then AA for the code */
    step(u, io, SUBUPD_STEP_ZERO);
    if (exchange(u, io, 0x00, 0x00) != 0)
        return fail(u, -EIO);
    step(u, io, SUBUPD_STEP_KEY);
    if (exchange(u, io, LOADER_KEY, (uint8_t)~LOADER_KEY) != 0)
        return fail(u, -EIO);
    step(u, io, SUBUPD_STEP_CODE);
    if (exchange(u, io, LOADER_CODE, LOADER_OK) != 0)
        return fail(u, -EIO);

    /* The version: no reply until the eighth byte */
    step(u, io, SUBUPD_STEP_VERSION);
    if ((putAll(io, (const uint8_t *)version, sizeof(version) - 1) != 0)
        || (exchange(u, io, (uint8_t)version[7], LOADER_OK) != 0))
        return fail(u, -EIO);

    /* The length: high (no reply), low; then both come back */
    step(u, io, SUBUPD_STEP_LENGTH);
    const uint8_t hi = (uint8_t)(len >> 8);
    const uint8_t lo = (uint8_t)len;
    if ((io->put(io->ctx, hi) != 0) || (exchange(u, io, lo, hi) != 0)
        || (reply(u, io, &b) != 0) || (b != lo))
        return fail(u, -EIO);
    return 0;
}

int subUpd_probe(struct subUpd *u, const struct subUpdIo *io)
{
    if (u->state != SUBUPD_IDLE)
        return -EPERM;
    const int ret = handshake(u, io, SUB_FLASHER_LEN);
    if (ret != 0)
        return ret;
    u->step = SUBUPD_STEP_NONE;
    u->state = SUBUPD_FAILED; /* nothing more on this session: reset the SUB */
    return 0;
}

int subUpd_upload(struct subUpd *u, const struct subUpdIo *io,
                  const uint8_t *prog, size_t len)
{
    if (u->state != SUBUPD_IDLE)
        return -EPERM;
    /* Only our flasher: never Icom's, never anything with 08 frames */
    if ((len != SUB_FLASHER_LEN) || (len > SUBF_MAX_SIZE)
        || (subUpd_crc32(0, prog, len) != SUB_FLASHER_CRC32))
        return -EINVAL;

    const int ret = handshake(u, io, len);
    if (ret != 0)
        return ret;

    /* The program itself, no replies; the loader then erases */
    u->step = SUBUPD_STEP_UPLOAD;
    uint8_t prev = LOADER_KEY ^ LOADER_CODE;
    uint8_t counter = 0x54;
    for (size_t i = 0; i < len; i++) {
        const uint8_t s = prog[i] ^ (uint8_t)(prev + counter);
        prev = prog[i];
        counter++;
        if (io->put(io->ctx, s) != 0)
            return fail(u, -EIO);
    }

    u->step = SUBUPD_STEP_ERASE;
    u->state = SUBUPD_ERASING;
    u->deadline = io->ms(io->ctx) + SUBUPD_ERASE_MS;
    return 0;
}

void subUpd_open(struct subUpd *u, uint32_t crc)
{
    memset(u, 0, sizeof(*u));
    u->lastRx = -1;
    u->crcWant = crc;
    u->next = SUBUPD_APP_START;
    u->written = SUBUPD_APP_START;
    memset(u->page, 0xFF, sizeof(u->page));
    memset(u->sig, 0xFF, sizeof(u->sig));
}

/** Send a flasher command: A5, op, args, CRC-16 of op and args. */
static int sendCmd(const struct subUpdIo *io, uint8_t op, const uint8_t *args,
                   size_t n)
{
    uint16_t c = subUpd_crc16(0xFFFFu, &op, 1);
    c = subUpd_crc16(c, args, n);
    const uint8_t head[2] = { SUBF_CMD, op };
    const uint8_t tail[2] = { (uint8_t)(c >> 8), (uint8_t)c };
    if ((putAll(io, head, 2) != 0) || (putAll(io, args, n) != 0)
        || (putAll(io, tail, 2) != 0))
        return -EIO;
    return 0;
}

/**
 * Collect a reply without blocking: 5A, op, status, len data bytes, CRC.
 * Bytes before the 5A are dropped.
 *
 * @return 1 while incomplete, zero once whole and checked (status in
 * u->status, data in u->rx from index 3), -EIO when malformed.
 */
static int takeReply(struct subUpd *u, const struct subUpdIo *io, uint8_t op,
                     uint8_t len)
{
    uint8_t b;
    int ret;
    while ((ret = io->get(io->ctx, &b)) == 0) {
        if ((u->rxLen == 0) && (b != SUBF_REPLY))
            continue;
        u->rx[u->rxLen++] = b;
        /* An error status comes without data */
        const uint8_t want =
            ((u->rxLen >= 3) && (u->rx[2] != SUBF_OK)) ? 5 : 5 + len;
        if (u->rxLen < want)
            continue;

        u->rxLen = 0;
        if ((u->rx[1] != op)
            || (subUpd_crc16(0xFFFFu, &u->rx[1], (size_t)want - 1) != 0))
            return -EIO;
        u->status = u->rx[2];
        return 0;
    }

    return (ret == -EAGAIN) ? 1 : -EIO;
}

/**
 * A command and its reply, blocking up to ms. Sent again when the flasher
 * found it garbled (it did nothing), and when the reply came back garbled
 * if again is set (commands that change nothing).
 *
 * @return zero with u->status; -EBADMSG for a garbled reply not asked
 * again, -ETIMEDOUT, -EIO.
 */
static int command(struct subUpd *u, const struct subUpdIo *io, uint8_t op,
                   const uint8_t *args, size_t n, uint8_t len, uint32_t ms,
                   bool again)
{
    for (int tries = 0; tries < 3; tries++) {
        u->rxLen = 0;
        if (sendCmd(io, op, args, n) != 0)
            return -EIO;
        const uint32_t start = io->ms(io->ctx);
        int ret;
        while ((ret = takeReply(u, io, op, len)) == 1)
            if ((uint32_t)(io->ms(io->ctx) - start) > ms)
                return -ETIMEDOUT;
        if (ret != 0) {
            if (!again)
                return -EBADMSG;
            continue;
        }
        if (u->status != SUBF_ERR_CRC)
            return 0;
    }
    return -EIO;
}

static void put24(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 16);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)v;
}

/** A CRC reply's value. */
static uint32_t replyCrc(const struct subUpd *u)
{
    return ((uint32_t)u->rx[3] << 24) | ((uint32_t)u->rx[4] << 16)
         | ((uint32_t)u->rx[5] << 8) | u->rx[6];
}

/** Whether the flash holds this page (a PROGRAM's reply was lost). */
static bool pageIn(struct subUpd *u, const struct subUpdIo *io, uint32_t addr,
                   const uint8_t *data)
{
    uint8_t args[6];
    put24(&args[0], addr);
    put24(&args[3], addr + SUBF_PAGE);
    return (command(u, io, SUBF_OP_CRC, args, sizeof(args), 4,
                    SUBUPD_REPLY_MS, true)
            == 0)
        && (u->status == SUBF_OK)
        && (replyCrc(u) == subUpd_crc32(0, data, SUBF_PAGE));
}

/**
 * The one way a PROGRAM reaches the flasher: a page of the area, in
 * ascending order, never twice; the signature page only once the rest of
 * the area checked out (SUBUPD_CHECKBODY's reply).
 */
static int sendProgram(struct subUpd *u, const struct subUpdIo *io,
                       uint32_t addr, const uint8_t *data)
{
    if ((addr < SUBUPD_APP_START) || (addr > SUBUPD_SIG_PAGE)
        || ((addr % SUBF_PAGE) != 0) || (addr < u->written))
        return fail(u, -EFAULT);
    if ((addr == SUBUPD_SIG_PAGE) != (u->state == SUBUPD_CHECKBODY))
        return fail(u, -EFAULT);
    if ((u->state != SUBUPD_WRITING) && (u->state != SUBUPD_CHECKBODY))
        return fail(u, -EFAULT);

    static uint8_t args[3 + SUBF_PAGE]; /* off the console's stack */
    put24(args, addr);
    memcpy(&args[3], data, SUBF_PAGE);
    /* Never sent twice (a page is programmed once): a reply that came
     * back garbled is settled by the page's CRC */
    const int ret = command(u, io, SUBF_OP_PROGRAM, args, sizeof(args), 0,
                            SUBUPD_REPLY_MS, false);
    u->status = (ret == 0) ? u->status : SUBF_ERR_VERIFY;
    if ((ret == -EBADMSG) && pageIn(u, io, addr, data))
        u->status = SUBF_OK;
    if (u->status != SUBF_OK)
        return fail(u, -EIO);

    u->written = addr + SUBF_PAGE;
    u->pages++;
    return 0;
}

/** A page is complete: program it, hold the signature's back. */
static int flushPage(struct subUpd *u, const struct subUpdIo *io,
                     uint32_t addr)
{
    int ret = 0;
    if (addr == SUBUPD_SIG_PAGE) {
        memcpy(u->sig, u->page, SUBF_PAGE);
    } else {
        bool blank = true;
        for (size_t i = 0; blank && (i < SUBF_PAGE); i++)
            blank = (u->page[i] == 0xFF);
        if (!blank) /* erased already: nothing to program */
            ret = sendProgram(u, io, addr, u->page);
    }
    memset(u->page, 0xFF, sizeof(u->page));
    return ret;
}

/** One byte of the stream into the CRC and the page; pages flush. */
static int take(struct subUpd *u, const struct subUpdIo *io, uint8_t b)
{
    u->crcRun = subUpd_crc32(u->crcRun, &b, 1);
    u->page[u->next % SUBF_PAGE] = b;
    u->next++;
    if (u->next == SUBUPD_SIG_PAGE)
        u->crcBody = u->crcRun;
    if ((u->next % SUBF_PAGE) == 0)
        return flushPage(u, io, u->next - SUBF_PAGE);
    return 0;
}

int subUpd_write(struct subUpd *u, const struct subUpdIo *io, uint32_t addr,
                 const uint8_t *data, size_t n)
{
    if (u->state != SUBUPD_WRITING)
        return -EPERM;
    if ((addr < u->next) || (addr < SUBUPD_APP_START) || (n == 0)
        || (addr > SUBUPD_APP_END) || (n > SUBUPD_APP_END - addr))
        return -EINVAL;

    while (u->next < addr)
        if (take(u, io, 0xFF) != 0)
            return -EIO;
    for (size_t i = 0; i < n; i++)
        if (take(u, io, data[i]) != 0)
            return -EIO;
    return 0;
}

static int askCrc(struct subUpd *u, const struct subUpdIo *io, uint32_t end)
{
    uint8_t args[6];
    put24(&args[0], SUBUPD_APP_START);
    put24(&args[3], end);
    u->rxLen = 0;
    if (sendCmd(io, SUBF_OP_CRC, args, sizeof(args)) != 0)
        return -EIO;
    u->deadline = io->ms(io->ctx) + SUBUPD_CRC_MS;
    return 0;
}

int subUpd_finish(struct subUpd *u, const struct subUpdIo *io)
{
    if (u->state != SUBUPD_WRITING)
        return -EPERM;

    while (u->next < SUBUPD_APP_END)
        if (take(u, io, 0xFF) != 0)
            return -EIO;
    if (u->crcRun != u->crcWant)
        return fail(u, -EBADMSG);
    if ((memcmp(&u->sig[SUBUPD_SIG_ADDR - SUBUPD_SIG_PAGE], signature,
                sizeof(signature))
         != 0)
        || (u->sig[0xFC] != 0x00) || (u->sig[0xFD] != 0x00)
        || (u->sig[0xFE] != 0x40) || (u->sig[0xFF] != 0x00))
        return fail(u, -ENOEXEC);

    if (askCrc(u, io, SUBUPD_SIG_PAGE) != 0)
        return fail(u, -EIO);
    u->state = SUBUPD_CHECKBODY;
    return 0;
}

int subUpd_poll(struct subUpd *u, const struct subUpdIo *io)
{
    const uint32_t now = io->ms(io->ctx);
    uint8_t b;
    int ret;

    switch (u->state) {
        case SUBUPD_ERASING:
            ret = io->get(io->ctx, &b);
            if (ret == -EAGAIN) {
                if ((int32_t)(now - u->deadline) > 0)
                    return fail(u, -ETIMEDOUT);
                return 1;
            }
            if ((ret != 0) || (b != LOADER_OK))
                return fail(u, -EIO); /* FF, then ERROR: the erase failed */

            /* The loader jumped to the flasher */
            u->step = SUBUPD_STEP_HELLO;
            if ((command(u, io, SUBF_OP_HELLO, NULL, 0, sizeof(u->hello),
                         SUBUPD_REPLY_MS, true)
                 != 0)
                || (u->status != SUBF_OK) || (memcmp(&u->rx[3], "ORTX", 4) != 0))
                return fail(u, -EIO);
            memcpy(u->hello, &u->rx[3], sizeof(u->hello));
            u->step = SUBUPD_STEP_NONE;
            u->state = SUBUPD_WRITING;
            return 0;

        case SUBUPD_CHECKBODY:
        case SUBUPD_CHECKALL: {
            ret = takeReply(u, io, SUBF_OP_CRC, 4);
            if (ret == 1) {
                if ((int32_t)(now - u->deadline) > 0)
                    return fail(u, -ETIMEDOUT);
                return 1;
            }
            if ((ret != 0) || (u->status != SUBF_OK))
                return fail(u, -EIO);

            u->got = replyCrc(u);
            const bool body = (u->state == SUBUPD_CHECKBODY);
            if (u->got != (body ? u->crcBody : u->crcWant))
                return fail(u, -EFAULT);
            if (!body) {
                u->state = SUBUPD_DONE;
                return 0;
            }

            /* The rest is in and right: the signature, its NUL last */
            if (sendProgram(u, io, SUBUPD_SIG_PAGE, u->sig) != 0)
                return -EIO;
            if (askCrc(u, io, SUBUPD_APP_END) != 0)
                return fail(u, -EIO);
            u->state = SUBUPD_CHECKALL;
            return 0;
        }

        default:
            return -EPERM;
    }
}

void subUpd_abort(struct subUpd *u)
{
    if ((u->state != SUBUPD_DONE) && (u->state != SUBUPD_IDLE))
        u->state = SUBUPD_FAILED;
}
