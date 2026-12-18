/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTXLINK_FRAME_CODEC_H
#define RTXLINK_FRAME_CODEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The C twin of rtxlink::FrameCodec (core/rtxlink/FrameCodec.hpp), for a
 * processor with no C++ library: the same frames (SOH, port, payload length
 * 16 bit little endian, payload, CRC-16/AUG-CCITT big endian), the same
 * resynchronisation and timeout. tests/unit/frame_codec_twin.cpp feeds both
 * the same bytes and checks they decode the same frames.
 *
 * Time is in milliseconds, as a 32-bit counter that may wrap.
 */

#define FRAME_CODEC_SOH 0x01
#define FRAME_CODEC_HEADER 4         ///< SOH, port and length
#define FRAME_CODEC_CRC 2            ///< CRC bytes
#define FRAME_CODEC_MAX_PAYLOAD 1026 ///< FrameCodec::MAX_PAYLOAD
#define FRAME_CODEC_TIMEOUT_MS 500   ///< From the SOH to the CRC

/** Bytes of a frame of a given payload: the size of each buffer. */
#define FRAME_CODEC_SIZE(payload) \
    (FRAME_CODEC_HEADER + (payload) + FRAME_CODEC_CRC)

/**
 * A codec; its members are private.
 */
struct frameCodec {
    uint8_t *rx;       ///< Frame being received
    uint8_t *tx;       ///< Frame being sent
    size_t maxPayload; ///< Longest payload of this link
    uint32_t start;    ///< Time the SOH of the frame arrived
    size_t len;        ///< Bytes of the frame received so far
    size_t ready;      ///< Frame read, dropped next
    uint32_t drops;    ///< Frames dropped
};

/**
 * Initialise a codec.
 *
 * @param c: codec.
 * @param rx: buffer of the frame being received, FRAME_CODEC_SIZE(maxPayload).
 * @param tx: buffer of the frame being sent, as large.
 * @param maxPayload: longest payload, at most FRAME_CODEC_MAX_PAYLOAD.
 */
void frameCodec_init(struct frameCodec *c, uint8_t *rx, uint8_t *tx,
                     size_t maxPayload);

/**
 * Encode a frame into the codec's transmit buffer.
 *
 * @param c: codec.
 * @param port: service of the frame.
 * @param payload: payload.
 * @param size: payload length.
 * @return frame size, zero if the payload is too long.
 */
size_t frameCodec_encode(struct frameCodec *c, uint8_t port,
                         const uint8_t *payload, size_t size);

/**
 * Drop what the decoder holds.
 *
 * @param c: codec.
 */
void frameCodec_reset(struct frameCodec *c);

/**
 * Give a received byte to the decoder, as FrameCodec::push().
 *
 * @param c: codec.
 * @param byte: received byte.
 * @param now: current time, in milliseconds.
 * @return true when a whole and valid frame is there.
 */
bool frameCodec_push(struct frameCodec *c, uint8_t byte, uint32_t now);

/**
 * Look for another frame in the bytes held, as FrameCodec::next().
 *
 * @param c: codec.
 * @param now: current time, in milliseconds.
 * @return true when a whole and valid frame is there.
 */
bool frameCodec_next(struct frameCodec *c, uint32_t now);

/** @return the port of the frame just decoded. */
static inline uint8_t frameCodec_port(const struct frameCodec *c)
{
    return c->rx[1];
}

/** @return the payload of the frame just decoded. */
static inline const uint8_t *frameCodec_payload(const struct frameCodec *c)
{
    return &c->rx[FRAME_CODEC_HEADER];
}

/** @return the payload length of the frame just decoded. */
static inline size_t frameCodec_payloadSize(const struct frameCodec *c)
{
    return (size_t)c->rx[2] | ((size_t)c->rx[3] << 8);
}

/** @return the frames dropped since the codec started. */
static inline uint32_t frameCodec_dropped(const struct frameCodec *c)
{
    return c->drops;
}

#ifdef __cplusplus
}
#endif

#endif // RTXLINK_FRAME_CODEC_H
