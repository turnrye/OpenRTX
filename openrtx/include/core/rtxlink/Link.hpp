/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTXLINK_LINK_H
#define RTXLINK_LINK_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/rtxlink/FrameCodec.hpp"
#include "interfaces/chardev.h"
#include <cstddef>
#include <cstdint>

namespace rtxlink
{

/**
 * A service on a link: it is given every frame of its ports.
 */
struct Service {
    /**
     * Handle a frame.
     *
     * @param ctx: the service's context.
     * @param port: port of the frame.
     * @param payload: payload of the frame.
     * @param len: payload length.
     * @param now: current time, in milliseconds.
     */
    void (*handle)(void *ctx, const uint8_t port, const uint8_t *payload,
                   const size_t len, const long long now);
    void *ctx;     ///< Given back to handle()
    uint8_t port;  ///< First port of the frames it takes
    uint8_t count; ///< Number of consecutive ports it takes
};

/**
 * One rtxlink line on a character device, carrying frames from its first
 * byte. A radio has one link for each line: a computer, or another processor
 * of the same radio. Frames are sent as soon as asked and received ones are
 * handed to the service of their port; frames of other ports are dropped.
 * A link is used from one thread.
 */
class Link
{
public:
    /**
     * Constructor.
     *
     * @param dev: character device, already initialised.
     * @param services: services of the link, kept by the caller.
     * @param nServices: number of services.
     * @param rx: buffer of the frame being received,
     * FrameCodec::frameSize(maxPayload) bytes.
     * @param tx: buffer of the frame being sent, as large.
     * @param maxPayload: longest payload carried by the link.
     */
    Link(const struct chardev *dev, const Service *services,
         const size_t nServices, uint8_t *rx, uint8_t *tx,
         const size_t maxPayload);

    /**
     * Destructor.
     */
    ~Link();

    /**
     * Read what arrived since the last call and hand each frame to its
     * service.
     *
     * @param now: current time, in milliseconds.
     */
    void task(const long long now);

    /**
     * Send a frame.
     *
     * @param port: port of the frame.
     * @param payload: payload, may be NULL when len is 0.
     * @param len: payload length.
     * @return zero on success, -EMSGSIZE if the payload is longer than the
     * link carries, or the device's negative error code.
     */
    int send(const uint8_t port, const uint8_t *payload, const size_t len);

    /**
     * Get the number of frames dropped since the link started: CRC errors,
     * impossible lengths and frames which took too long.
     *
     * @return dropped frames.
     */
    uint32_t dropped() const
    {
        return codec.dropped();
    }

private:
    static constexpr size_t READ_CHUNK = 64; ///< Bytes read at once

    FrameCodec codec;                        ///< Frames of the link
    const struct chardev *const dev;         ///< Device of the link
    const Service *const services;           ///< Services of the link
    const size_t nServices;                  ///< Number of services
};

} // namespace rtxlink

#endif // RTXLINK_LINK_H
