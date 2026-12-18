/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <errno.h>
#include <string.h>
#include "dsp_update.h"

/* What Image A boots on (0xE3CE compares flash 0x3FFFC with these). */
static const uint8_t marker[4] = { 'I', 'C', 'O', 'M' };

uint32_t dspUpd_crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }

    return ~crc;
}

uint32_t dspUpd_areaCrc(uint32_t len, uint32_t crc)
{
    static const uint8_t ff[64] = {
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    };
    uint32_t left = (len < DSPUPD_MAX_IMAGE) ? DSPUPD_MAX_IMAGE - len : 0;

    while (left > 0) {
        const size_t n = (left < sizeof(ff)) ? left : sizeof(ff);
        crc = dspUpd_crc32(crc, ff, n);
        left -= n;
    }

    return crc;
}

/** The byte that goes to flash address at after the image: fill, marker. */
static uint8_t fillByte(uint32_t at)
{
    return (at >= DSPUPD_MARKER) ? marker[at - DSPUPD_MARKER] : 0xFF;
}

/** The session stops here, before any marker. */
static int fail(struct dspUpd *u, int err)
{
    u->state = DSPUPD_FAILED;
    return err;
}

/**
 * The one way a CF frame reaches Image A. Image A writes each one at its
 * own counter (from 0x10000, +8 per frame), so u->sent is where it lands:
 * inside 0x10000-0x3FFFF, in order, and the frame holding the marker only
 * once the image checked out (padding).
 */
static int sendCf(struct dspUpd *u, const uint8_t *data,
                  const struct dspUpdIo *io)
{
    const uint32_t at = u->sent;

    if ((at < DSPUPD_BASE) || ((at % DSPUPD_CF_DATA) != 0)
        || (at > DSPUPD_END - DSPUPD_CF_DATA))
        return fail(u, -EFAULT);
    if ((at + DSPUPD_CF_DATA > DSPUPD_MARKER) && (u->state != DSPUPD_PADDING))
        return fail(u, -EFAULT);
    if ((u->state != DSPUPD_WRITING) && (u->state != DSPUPD_PADDING))
        return fail(u, -EFAULT);

    uint8_t f[DSPUPD_CF_LEN];
    f[0] = DSPUPD_CF_LEN - 1u; /* OP, 8 bytes, FF */
    f[1] = 0xCF;
    memcpy(&f[2], data, DSPUPD_CF_DATA);
    f[DSPUPD_CF_LEN - 1] = 0xFF;
    if (io->cf(io->ctx, f, sizeof(f)) != 0)
        return fail(u, -EIO);

    u->sent += DSPUPD_CF_DATA;
    return 0;
}

int dspUpd_open(struct dspUpd *u, uint32_t len, uint32_t crc)
{
    memset(u, 0, sizeof(*u));
    if ((len == 0) || (len > DSPUPD_MAX_IMAGE))
        return -EINVAL;

    u->len = len;
    u->crcWant = crc;
    u->next = DSPUPD_BASE;
    u->sent = DSPUPD_BASE;
    u->state = DSPUPD_OPEN;
    return 0;
}

size_t dspUpd_enterFrame(uint8_t *out)
{
    /* Image A 0xEC56 takes 04 C1 with the two bytes at word 0x79C5 */
    static const uint8_t c1[] = { 0x04, 0xC1, 0x34, 0x84, 0xFF };

    memcpy(out, c1, sizeof(c1));
    return sizeof(c1);
}

int dspUpd_entered(struct dspUpd *u)
{
    if (u->state != DSPUPD_OPEN)
        return -EPERM;

    u->state = DSPUPD_WRITING;
    return 0;
}

int dspUpd_write(struct dspUpd *u, uint32_t addr, const uint8_t *data,
                 size_t n, const struct dspUpdIo *io)
{
    if (u->state != DSPUPD_WRITING)
        return -EPERM;
    if ((addr != u->next) || (n == 0)
        || (n > DSPUPD_BASE + u->len - u->next))
        return -EINVAL;

    u->crcImage = dspUpd_crc32(u->crcImage, data, n);
    u->next += (uint32_t)n;
    while (n--) {
        u->stage[u->staged++] = *data++;
        if (u->staged < DSPUPD_CF_DATA)
            continue;

        u->staged = 0;
        const int ret = sendCf(u, u->stage, io);
        if (ret != 0)
            return ret;
    }

    return 0;
}

int dspUpd_finish(struct dspUpd *u)
{
    if (u->state != DSPUPD_WRITING)
        return -EPERM;
    if (u->next != DSPUPD_BASE + u->len)
        return fail(u, -EMSGSIZE);
    if (u->crcImage != u->crcWant)
        return fail(u, -EBADMSG);

    u->state = DSPUPD_PADDING;
    return 0;
}

int dspUpd_pad(struct dspUpd *u, const struct dspUpdIo *io, unsigned max)
{
    if (u->state != DSPUPD_PADDING)
        return -EPERM;

    for (unsigned i = 0; (i < max) && (u->sent < DSPUPD_END); i++) {
        /* The image's last bytes, completed with the fill */
        while (u->staged < DSPUPD_CF_DATA) {
            u->stage[u->staged] = fillByte(u->sent + u->staged);
            u->staged++;
        }

        u->staged = 0;
        const int ret = sendCf(u, u->stage, io);
        if (ret != 0)
            return ret;
    }

    if (u->sent < DSPUPD_END)
        return 1;

    u->state = DSPUPD_DONE;
    return 0;
}

void dspUpd_abort(struct dspUpd *u)
{
    if (u->state != DSPUPD_DONE)
        u->state = DSPUPD_FAILED;
}
