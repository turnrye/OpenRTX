/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 SUB CPU end of the SUB line, see sub_line.h.
 */
#include "sub_line.h"

void subLine_init(struct subLine *l)
{
    l->head = 0;
    l->count = 0;
    l->cur = 0;
    l->armed = 0;
    l->dirty = true;
    for (size_t b = 0; b < 2; b++) {
        l->take[b] = 0;
        for (size_t i = 0; i < SUB_LINE_BURST; i++)
            l->tx[b][i] = 0;
    }

    for (size_t i = 0; i < SUB_LINE_BURST; i++)
        l->rx[i] = 0;
}

bool subLine_write(struct subLine *l, const uint8_t *buf, size_t len)
{
    if (len > (size_t)(SUB_LINE_QUEUE - l->count))
        return false;

    for (size_t i = 0; i < len; i++) {
        l->q[(l->head + l->count) % SUB_LINE_QUEUE] = buf[i];
        l->count++;
    }

    l->dirty = true;
    return true;
}

void subLine_offer(struct subLine *l)
{
    const uint8_t next = (uint8_t)(l->cur ^ 1u);
    const uint16_t n = (l->count < SUB_LINE_BURST) ? l->count : SUB_LINE_BURST;

    for (uint16_t i = 0; i < SUB_LINE_BURST; i++)
        l->tx[next][i] = (i < n) ? l->q[(l->head + i) % SUB_LINE_QUEUE] : 0;

    l->take[next] = (uint8_t)n;
    l->cur = next; // One byte: a burst arms the old block or this one
    l->dirty = false;
}

bool subLine_done(struct subLine *l, size_t rxLen, bool error)
{
    l->dirty = true;
    if (error || (rxLen != SUB_LINE_BURST))
        return false;

    const uint8_t take = l->take[l->armed];
    l->head = (uint16_t)((l->head + take) % SUB_LINE_QUEUE);
    l->count = (uint16_t)(l->count - take);
    l->take[0] = 0;
    l->take[1] = 0;

    return true;
}

bool subLine_isLoaderFrame(const uint8_t *rx, size_t len)
{
    if ((len < 3) || (rx[0] != 0xFB) || (rx[1] != 0x02) || (rx[2] != 0xFE))
        return false;

    for (size_t i = 3; i < len; i++) {
        if (rx[i] != 0x00)
            return false;
    }

    return true;
}
