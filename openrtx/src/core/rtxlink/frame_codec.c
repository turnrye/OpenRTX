/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/rtxlink/frame_codec.h"
#include "core/crc.h"

/** Payload length a frame announces. */
static size_t payloadLen(const uint8_t *frame)
{
    return (size_t)frame[2] | ((size_t)frame[3] << 8);
}

/** Move bytes down within the receive buffer. */
static void moveDown(uint8_t *dst, const uint8_t *src, size_t n)
{
    while (n-- > 0)
        *dst++ = *src++;
}

void frameCodec_init(struct frameCodec *c, uint8_t *rx, uint8_t *tx,
                     size_t maxPayload)
{
    c->rx = rx;
    c->tx = tx;
    c->maxPayload = (maxPayload < FRAME_CODEC_MAX_PAYLOAD) ?
                        maxPayload :
                        FRAME_CODEC_MAX_PAYLOAD;
    c->start = 0;
    c->drops = 0;
    frameCodec_reset(c);
}

size_t frameCodec_encode(struct frameCodec *c, uint8_t port,
                         const uint8_t *payload, size_t size)
{
    if (size > c->maxPayload)
        return 0;

    c->tx[0] = FRAME_CODEC_SOH;
    c->tx[1] = port;
    c->tx[2] = (uint8_t)(size & 0xFF);
    c->tx[3] = (uint8_t)(size >> 8);
    for (size_t i = 0; i < size; i++)
        c->tx[FRAME_CODEC_HEADER + i] = payload[i];

    // The CRC covers everything between the SOH and itself
    uint16_t crc = crc_augCcitt(&c->tx[1], FRAME_CODEC_HEADER - 1 + size);
    c->tx[FRAME_CODEC_HEADER + size] = (uint8_t)(crc >> 8);
    c->tx[FRAME_CODEC_HEADER + size + 1] = (uint8_t)(crc & 0xFF);

    return FRAME_CODEC_SIZE(size);
}

void frameCodec_reset(struct frameCodec *c)
{
    c->len = 0;
    c->ready = 0;
}

/**
 * Drop the bytes held up to the next SOH found from a position.
 */
static void resync(struct frameCodec *c, size_t from, uint32_t now)
{
    size_t soh = c->len;

    for (size_t i = from; i < c->len; i++) {
        if (c->rx[i] == FRAME_CODEC_SOH) {
            soh = i;
            break;
        }
    }

    if (soh == c->len) {
        c->len = 0;
        return;
    }

    moveDown(c->rx, &c->rx[soh], c->len - soh);
    c->len -= soh;
    c->start = now;
}

/**
 * Whether the bytes held start with a whole and valid frame.
 */
static bool check(struct frameCodec *c, uint32_t now)
{
    while (c->len > 0) {
        if (c->rx[0] != FRAME_CODEC_SOH) {
            resync(c, 0, now);
            continue;
        }

        if (c->len < FRAME_CODEC_HEADER)
            return false;

        size_t plen = payloadLen(c->rx);
        size_t total = FRAME_CODEC_SIZE(plen);

        if (plen > c->maxPayload) {
            c->drops++;
            resync(c, 1, now);
            continue;
        }

        if (c->len < total)
            return false;

        // The CRC of the protected bytes and the CRC itself gives zero
        if (crc_augCcitt(&c->rx[1], total - 1) == 0) {
            c->ready = total;
            return true;
        }

        c->drops++;
        resync(c, 1, now);
    }

    return false;
}

/**
 * Drop the frame read, keeping the bytes which came after it.
 */
static void dropReady(struct frameCodec *c, uint32_t now)
{
    if (c->ready == 0)
        return;

    moveDown(c->rx, &c->rx[c->ready], c->len - c->ready);
    c->len -= c->ready;
    c->ready = 0;
    c->start = now;
}

bool frameCodec_push(struct frameCodec *c, uint8_t byte, uint32_t now)
{
    dropReady(c, now);

    // A frame which takes too long is discarded
    if ((c->len > 0) && ((uint32_t)(now - c->start) > FRAME_CODEC_TIMEOUT_MS)) {
        c->drops++;
        c->len = 0;
    }

    if (c->len == 0) {
        if (byte != FRAME_CODEC_SOH)
            return false;

        c->start = now;
    }

    c->rx[c->len++] = byte;

    return check(c, now);
}

bool frameCodec_next(struct frameCodec *c, uint32_t now)
{
    dropReady(c, now);

    return check(c, now);
}
