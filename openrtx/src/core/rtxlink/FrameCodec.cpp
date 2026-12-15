/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/rtxlink/FrameCodec.hpp"
#include "core/crc.h"
#include <algorithm>

using namespace rtxlink;

// Odr-used constants need a definition under C++14
constexpr uint8_t FrameCodec::SOH;
constexpr size_t FrameCodec::MAX_PAYLOAD;
constexpr long long FrameCodec::TIMEOUT_MS;
constexpr size_t FrameCodec::HEADER_SIZE;
constexpr size_t FrameCodec::CRC_SIZE;

/**
 * Get the payload length a frame announces.
 *
 * @param frame: frame, at least its header.
 * @return payload length.
 */
static size_t payloadLen(const uint8_t *frame)
{
    return frame[2] | (frame[3] << 8);
}

FrameCodec::FrameCodec(uint8_t *rx, uint8_t *tx, const size_t maxPayload) :
    rxBuf(rx), txBuf(tx), maxPayload(std::min(maxPayload, MAX_PAYLOAD)),
    start(0), drops(0)
{
    reset();
}

FrameCodec::~FrameCodec()
{
}

size_t FrameCodec::encode(const uint8_t port, const uint8_t *payload,
                          const size_t size)
{
    if (size > maxPayload)
        return 0;

    txBuf[0] = SOH;
    txBuf[1] = port;
    txBuf[2] = size & 0xFF;
    txBuf[3] = size >> 8;
    std::copy_n(payload, size, &txBuf[HEADER_SIZE]);

    // The CRC covers everything between the SOH and itself
    uint16_t crc = crc_augCcitt(&txBuf[1], HEADER_SIZE - 1 + size);
    txBuf[HEADER_SIZE + size] = crc >> 8;
    txBuf[HEADER_SIZE + size + 1] = crc & 0xFF;

    return HEADER_SIZE + size + CRC_SIZE;
}

void FrameCodec::reset()
{
    len = 0;
    ready = 0;
}

void FrameCodec::resync(const size_t from, const long long now)
{
    uint8_t *end = rxBuf + len;
    uint8_t *soh = end;

    if (len > from)
        soh = std::find(rxBuf + from, end, SOH);

    if (soh == end) {
        len = 0;
        return;
    }

    len = std::copy(soh, end, rxBuf) - rxBuf;
    start = now;
}

bool FrameCodec::check(const long long now)
{
    while (len > 0) {
        if (rxBuf[0] != SOH) {
            resync(0, now);
            continue;
        }

        if (len < HEADER_SIZE)
            return false;

        size_t plen = payloadLen(rxBuf);
        size_t total = frameSize(plen);

        if (plen > maxPayload) {
            drops++;
            resync(1, now);
            continue;
        }

        if (len < total)
            return false;

        // The CRC of the protected bytes and the CRC itself gives zero
        if (crc_augCcitt(&rxBuf[1], total - 1) == 0) {
            ready = total;
            return true;
        }

        drops++;
        resync(1, now);
    }

    return false;
}

void FrameCodec::dropReady(const long long now)
{
    if (ready == 0)
        return;

    uint8_t *end = rxBuf + len;

    len = std::copy(rxBuf + ready, end, rxBuf) - rxBuf;
    ready = 0;
    start = now;
}

bool FrameCodec::push(const uint8_t byte, const long long now)
{
    dropReady(now);

    // A frame which takes too long is discarded
    if ((len > 0) && ((now - start) > TIMEOUT_MS)) {
        drops++;
        len = 0;
    }

    if (len == 0) {
        if (byte != SOH)
            return false;

        start = now;
    }

    rxBuf[len++] = byte;

    return check(now);
}

bool FrameCodec::next(const long long now)
{
    dropReady(now);

    return check(now);
}

size_t FrameCodec::payloadSize() const
{
    return payloadLen(rxBuf);
}
