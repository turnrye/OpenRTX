/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <errno.h>
#include <string.h>
#include "dsp_afsk.h"

void dspAfsk_rxReset(struct dspAfskRx *rx, uint8_t bands)
{
    /* Nothing kept while the queue empties */
    rx->bands = 0;
    rx->head = 0;
    rx->tail = 0;
    rx->opened[0] = false;
    rx->opened[1] = false;
    rx->bands = bands & 0x03u;
}

bool dspAfsk_rxPush(struct dspAfskRx *rx, const uint8_t *payload, size_t len)
{
    if ((len < RXF_DATA) || (len != (size_t)RXF_DATA + payload[RXF_LEN]))
        return false;

    const uint8_t band = payload[RXF_BAND] & 1u;
    const uint8_t flags = payload[RXF_FLAGS];
    const uint8_t n = payload[RXF_LEN];
    struct dspAfskFrame *f = &rx->open[band];

    if ((rx->bands & (1u << band)) == 0)
        return false;

    if ((flags & RXF_CONT) != 0) {
        /* The rest of a frame whose start we have */
        if (!rx->opened[band] || ((size_t)f->len + n > AFSK_MAX_FRAME)) {
            rx->opened[band] = false;
            rx->broken++;
            return false;
        }
    } else {
        if (rx->opened[band])
            rx->broken++;
        f->len = 0;
        f->band = band;
        f->level = payload[RXF_LEVEL];
    }

    memcpy(&f->data[f->len], &payload[RXF_DATA], n);
    f->len = (uint16_t)(f->len + n);
    rx->opened[band] = ((flags & RXF_MORE) != 0);
    if (rx->opened[band] || (f->len == 0))
        return false;

    const uint8_t next = (uint8_t)((rx->head + 1u) % DSPAFSK_RX_SLOTS);
    if (next == rx->tail) {
        rx->drops++;
        return false;
    }

    rx->slot[rx->head] = *f;
    rx->head = next;
    rx->frames[band]++;
    return true;
}

int dspAfsk_rxTake(struct dspAfskRx *rx, uint8_t *buf, size_t size,
                   uint8_t *band, uint8_t *level)
{
    if (rx->tail == rx->head)
        return 0;

    const struct dspAfskFrame *f = &rx->slot[rx->tail];
    int ret = -EMSGSIZE;
    if (f->len <= size) {
        memcpy(buf, f->data, f->len);
        ret = f->len;
    }
    if (band != NULL)
        *band = f->band;
    if (level != NULL)
        *level = f->level;

    rx->tail = (uint8_t)((rx->tail + 1u) % DSPAFSK_RX_SLOTS);
    return ret;
}

size_t dspAfsk_buildTx(uint8_t *out, size_t size, const uint8_t *frame,
                       size_t len, uint8_t txDelay10ms)
{
    if ((len == 0) || (len > AFSK_MAX_FRAME))
        return 0;

    size_t at = 0;
    size_t done = 0;
    while (done < len) {
        size_t n = len - done;
        if (n > TXF_MAX)
            n = TXF_MAX;

        const size_t payload = TXF_DATA + n;
        if (at + payload + 3u > size)
            return 0;

        uint8_t flags = 0;
        if (done > 0)
            flags |= TXF_CONT;
        if (done + n < len)
            flags |= TXF_MORE;

        out[at] = (uint8_t)(payload + 2u); /* LEN: OP, payload, terminator */
        out[at + 1] = OP_TX_FRAME;
        out[at + 2 + TXF_FLAGS] = flags;
        out[at + 2 + TXF_TXDELAY] = (done == 0) ? txDelay10ms : 0;
        out[at + 2 + TXF_LEN] = (uint8_t)n;
        memcpy(&out[at + 2 + TXF_DATA], &frame[done], n);
        out[at + 2 + payload] = 0xFF;

        at += payload + 3u;
        done += n;
    }

    return at;
}
