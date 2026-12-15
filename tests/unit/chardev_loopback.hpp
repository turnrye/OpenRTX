/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CHARDEV_LOOPBACK_H
#define CHARDEV_LOOPBACK_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "interfaces/chardev.h"
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>

/**
 * Two character devices wired to each other, for the tests of what runs on a
 * link: bytes written to one end are read from the other. A test can hold the
 * bytes back, as a slow line would, and change them on the way. Each end may
 * be used from its own thread.
 */
class LoopbackPair
{
public:
    /**
     * Constructor.
     */
    LoopbackPair();

    /**
     * Destructor.
     */
    ~LoopbackPair();

    /**
     * Get one end of the pair.
     *
     * @param side: 0 or 1.
     * @return the character device of that end.
     */
    const struct chardev *end(const int side) const;

    /**
     * Bytes written by an end and not read yet by the other.
     *
     * @param side: end that wrote them.
     * @return the bytes in flight.
     */
    std::deque<uint8_t> &inFlight(const int side);

    /**
     * Total bytes written by an end since the pair was made.
     *
     * @param side: end that wrote them.
     * @return bytes written.
     */
    size_t written(const int side) const;

    /**
     * Hold the bytes an end writes: the other end reads nothing until they
     * are let through again.
     *
     * @param side: end whose bytes are held.
     * @param hold: true to hold, false to let them through again.
     */
    void hold(const int side, const bool hold);

    /**
     * Change each byte an end writes, before it is queued.
     *
     * @param side: end whose bytes are changed.
     * @param fn: function given the byte and its position since the pair was
     * made, returning the byte to queue; empty for none.
     */
    void corrupt(const int side, std::function<uint8_t(uint8_t, size_t)> fn);

private:
    /**
     * One end: what it wrote, for the other end to read.
     */
    struct End {
        std::deque<uint8_t> bytes;                     ///< Not read yet
        std::function<uint8_t(uint8_t, size_t)> alter; ///< Changes on the way
        size_t total;                                  ///< Written so far
        bool held;                                     ///< Bytes held back
    };

    static ssize_t read(const struct chardev *dev, void *data,
                        const size_t len);
    static ssize_t write(const struct chardev *dev, const void *data,
                         const size_t len);
    static int nop(const struct chardev *dev);
    static int ioctl(const struct chardev *dev, const int cmd, const void *arg);

    static const struct chardev_api API;

    struct Side {
        LoopbackPair *pair;
        int index;
    };

    End ends[2];
    Side sides[2];
    struct chardev devs[2];
    std::mutex lock; ///< Guards the ends
};

#endif // CHARDEV_LOOPBACK_H
