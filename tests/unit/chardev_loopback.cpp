/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "chardev_loopback.hpp"
#include <cerrno>

const struct chardev_api LoopbackPair::API = {
    LoopbackPair::nop,   LoopbackPair::nop,   LoopbackPair::read,
    LoopbackPair::write, LoopbackPair::ioctl,
};

LoopbackPair::LoopbackPair() :
    ends{ { {}, {}, 0, false }, { {}, {}, 0, false } },
    sides{ { this, 0 }, { this, 1 } },
    devs{ { nullptr, &sides[0], &API }, { nullptr, &sides[1], &API } }
{
}

LoopbackPair::~LoopbackPair()
{
}

const struct chardev *LoopbackPair::end(const int side) const
{
    return &devs[side];
}

std::deque<uint8_t> &LoopbackPair::inFlight(const int side)
{
    return ends[side].bytes;
}

size_t LoopbackPair::written(const int side) const
{
    return ends[side].total;
}

void LoopbackPair::hold(const int side, const bool hold)
{
    ends[side].held = hold;
}

void LoopbackPair::corrupt(const int side,
                           std::function<uint8_t(uint8_t, size_t)> fn)
{
    ends[side].alter = fn;
}

ssize_t LoopbackPair::read(const struct chardev *dev, void *data,
                           const size_t len)
{
    const Side *s = static_cast<const Side *>(dev->data);
    std::lock_guard<std::mutex> guard(s->pair->lock);
    End &from = s->pair->ends[1 - s->index];
    uint8_t *out = static_cast<uint8_t *>(data);
    size_t n = 0;

    if (from.held)
        return 0;

    while ((n < len) && (from.bytes.empty() == false)) {
        out[n++] = from.bytes.front();
        from.bytes.pop_front();
    }

    return static_cast<ssize_t>(n);
}

ssize_t LoopbackPair::write(const struct chardev *dev, const void *data,
                            const size_t len)
{
    const Side *s = static_cast<const Side *>(dev->data);
    std::lock_guard<std::mutex> guard(s->pair->lock);
    End &to = s->pair->ends[s->index];
    const uint8_t *in = static_cast<const uint8_t *>(data);

    for (size_t i = 0; i < len; i++) {
        uint8_t b = in[i];
        if (to.alter)
            b = to.alter(b, to.total);

        to.bytes.push_back(b);
        to.total++;
    }

    return static_cast<ssize_t>(len);
}

int LoopbackPair::nop(const struct chardev *dev)
{
    (void)dev;
    return 0;
}

int LoopbackPair::ioctl(const struct chardev *dev, const int cmd,
                        const void *arg)
{
    (void)dev;
    (void)cmd;
    (void)arg;
    return -ENOTSUP;
}
