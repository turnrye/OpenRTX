/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_OUTBOX_H
#define PEER_OUTBOX_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>

namespace peer
{

/**
 * Frames waiting to be sent on a link, in order: each is a port and a
 * payload, kept whole in a ring of bytes.
 */
class Outbox
{
public:
    /**
     * Constructor.
     */
    Outbox();

    /**
     * Destructor.
     */
    ~Outbox();

    /**
     * Queue a frame.
     *
     * @param port: port of the frame.
     * @param payload: payload.
     * @param len: payload length.
     * @return false if there is no room for it.
     */
    bool push(const uint8_t port, const uint8_t *payload, const size_t len);

    /**
     * Get the frame at the head of the queue, left queued.
     *
     * @param port: set to its port.
     * @param payload: filled with its payload, room for SIZE bytes.
     * @return its payload length, -1 if the queue is empty.
     */
    int peek(uint8_t &port, uint8_t *payload) const;

    /**
     * Drop the frame at the head of the queue.
     */
    void pop();

    /**
     * Drop every frame.
     */
    void clear();

    /**
     * @return true if no frame is queued.
     */
    bool empty() const
    {
        return used == 0;
    }

    static constexpr size_t SIZE = 1200; ///< Bytes of frames and headers

private:
    static constexpr size_t ENTRY_HEADER = 3; ///< Length (2) and port

    uint8_t at(const size_t pos) const;

    std::array<uint8_t, SIZE> ring; ///< Queued frames
    size_t head;                    ///< Position of the oldest frame
    size_t used;                    ///< Bytes in use
};

} // namespace peer

#endif // PEER_OUTBOX_H
