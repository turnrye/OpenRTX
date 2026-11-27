/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTXLINK_FRAMECODEC_H
#define RTXLINK_FRAMECODEC_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>

namespace rtxlink
{

/**
 * Frames of the rtxlink data channel: SOH, port, payload length (16 bit,
 * little endian), payload, CRC-16/AUG-CCITT of port, length and payload
 * (big endian). The codec encodes the frames sent and decodes the ones
 * received.
 */
class FrameCodec
{
public:
    static constexpr uint8_t SOH = 0x01;
    /// A DAT block: 1024 data bytes, 2 of sequence
    static constexpr size_t MAX_PAYLOAD = 1026;
    /// Longest time from the SOH to the CRC
    static constexpr long long TIMEOUT_MS = 500;

    /**
     * Services of the data channel.
     */
    enum Port : uint8_t {
        PORT_STDIO = 0x00, ///< Console input and output
        PORT_FMP = 0x02,   ///< File management protocol
        PORT_DAT = 0x03,   ///< Bulk data blocks
    };

    /**
     * Constructor.
     */
    FrameCodec();

    /**
     * Destructor.
     */
    ~FrameCodec();

    /**
     * Encode a frame, to be read with encoded().
     *
     * @param port: service of the frame.
     * @param payload: payload.
     * @param size: payload length, at most MAX_PAYLOAD.
     * @return frame size, zero if the payload is too long.
     */
    size_t encode(const uint8_t port, const uint8_t *payload,
                  const size_t size);

    /**
     * Get the frame just encoded.
     *
     * @return frame, of the size encode() returned.
     */
    const uint8_t *encoded() const
    {
        return txBuf.data();
    }

    /**
     * Drop what the decoder holds.
     */
    void reset();

    /**
     * Give a received byte to the decoder. Bytes outside a frame are
     * discarded, and a frame with a wrong CRC is too: the search for the next
     * frame starts again from the byte after its SOH.
     *
     * @param byte: received byte.
     * @param now: current time, in milliseconds.
     * @return true when a whole and valid frame is there, to be read with
     * port() and payload() before the next call.
     */
    bool push(const uint8_t byte, const long long now);

    /**
     * Look for another frame in the bytes held after the one just read: a
     * frame with a wrong CRC can leave whole frames behind it.
     *
     * @param now: current time, in milliseconds.
     * @return true when a whole and valid frame is there, as for push().
     */
    bool next(const long long now);

    /**
     * Get the port of the frame just decoded.
     *
     * @return port of the frame.
     */
    uint8_t port() const
    {
        return rxBuf[1];
    }

    /**
     * Get the payload of the frame just decoded.
     *
     * @return payload of the frame, payloadSize() bytes.
     */
    const uint8_t *payload() const
    {
        return &rxBuf[HEADER_SIZE];
    }

    /**
     * Get the payload length of the frame just decoded.
     *
     * @return payload length.
     */
    size_t payloadSize() const;

private:
    /**
     * Drop the bytes held up to the next SOH found from a position: the
     * length of a frame which failed its CRC cannot be trusted, so the search
     * goes on from the byte after its SOH.
     *
     * @param from: position of the first byte searched.
     * @param now: current time, in milliseconds.
     */
    void resync(const size_t from, const long long now);

    /**
     * Whether the bytes held start with a whole frame, a valid one. A frame
     * announcing too long a payload, or failing its CRC, is dropped.
     *
     * @param now: current time, in milliseconds.
     * @return true when a valid frame is there.
     */
    bool check(const long long now);

    /**
     * Drop the frame read, keeping the bytes which came after it.
     *
     * @param now: current time, in milliseconds.
     */
    void dropReady(const long long now);

    static constexpr size_t HEADER_SIZE = 4; ///< SOH, port and length
    static constexpr size_t CRC_SIZE = 2;
    static constexpr size_t MAX_SIZE = HEADER_SIZE + MAX_PAYLOAD + CRC_SIZE;

    long long start;                     ///< Time the SOH of the frame arrived
    size_t len;                          ///< Bytes of the frame received so far
    size_t ready;                        ///< Frame read, dropped next
    std::array<uint8_t, MAX_SIZE> rxBuf; ///< Frame being received
    std::array<uint8_t, MAX_SIZE> txBuf; ///< Frame being sent
};

} // namespace rtxlink

#endif // RTXLINK_FRAMECODEC_H
