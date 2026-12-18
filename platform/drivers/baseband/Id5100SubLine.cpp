/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit end of the SUB line, see Id5100SubLine.hpp.
 */
#include "Id5100SubLine.hpp"
#include <cerrno>

namespace id5100
{

constexpr size_t SubLine::BURST;
constexpr size_t SubLine::QUEUE;

namespace
{

int lineInit(const struct chardev *)
{
    return 0;
}

int lineTerminate(const struct chardev *)
{
    return 0;
}

ssize_t lineRead(const struct chardev *dev, void *data, const size_t len)
{
    return static_cast<SubLine *>(dev->data)->read(static_cast<uint8_t *>(data),
                                                   len);
}

ssize_t lineWrite(const struct chardev *dev, const void *data, const size_t len)
{
    return static_cast<SubLine *>(dev->data)->write(
        static_cast<const uint8_t *>(data), len);
}

int lineIoctl(const struct chardev *, const int, const void *)
{
    return 0;
}

const struct chardev_api lineApi = { lineInit, lineTerminate, lineRead,
                                     lineWrite, lineIoctl };

} // namespace

SubLine::SubLine(const Wire &wire) : wire(wire), cdev{ nullptr, this, &lineApi }
{
    pthread_mutex_init(&mutex, nullptr);
}

ssize_t SubLine::write(const uint8_t *buf, size_t len)
{
    // A frame goes whole or not at all: a part would break the next one too
    pthread_mutex_lock(&mutex);
    if (len > (QUEUE - txCount)) {
        pthread_mutex_unlock(&mutex);
        return -ENOSPC;
    }

    for (size_t i = 0; i < len; i++)
        txq[(txHead + txCount + i) % QUEUE] = buf[i];
    txCount += len;
    pthread_mutex_unlock(&mutex);

    return static_cast<ssize_t>(len);
}

ssize_t SubLine::read(uint8_t *buf, size_t len)
{
    pthread_mutex_lock(&mutex);
    size_t n = (len < rxCount) ? len : rxCount;
    for (size_t i = 0; i < n; i++)
        buf[i] = rxq[(rxHead + i) % QUEUE];
    rxHead = (rxHead + n) % QUEUE;
    rxCount -= n;
    pthread_mutex_unlock(&mutex);

    return static_cast<ssize_t>(n);
}

void SubLine::flush()
{
    pthread_mutex_lock(&mutex);
    txHead = txCount = 0;
    rxHead = rxCount = 0;
    pthread_mutex_unlock(&mutex);
}

unsigned SubLine::poll(unsigned maxBursts)
{
    unsigned done = 0;

    while (done < maxBursts) {
        uint8_t tx[BURST], rx[BURST];
        size_t take;

        pthread_mutex_lock(&mutex);
        take = (txCount < BURST) ? txCount : BURST;
        for (size_t i = 0; i < BURST; i++)
            tx[i] = (i < take) ? txq[(txHead + i) % QUEUE] : 0x00;
        const bool due = (take > 0) || wire.attention();
        pthread_mutex_unlock(&mutex);

        if (!due)
            break;

        // The wire runs without the lock: writers queue meanwhile
        const bool ok = wire.burst(tx, rx, BURST);
        done++;
        if (!ok) {
            nFailed++;
            break;
        }

        nBursts++;
        pthread_mutex_lock(&mutex);
        txHead = (txHead + take) % QUEUE;
        txCount -= take;
        // Padding and all: the frame decoder skips what is outside frames.
        // A full queue (no reader) loses bytes, as an overrun would
        for (size_t i = 0; (i < BURST) && (rxCount < QUEUE); i++) {
            rxq[(rxHead + rxCount) % QUEUE] = rx[i];
            rxCount++;
        }
        pthread_mutex_unlock(&mutex);
    }

    return done;
}

} // namespace id5100
