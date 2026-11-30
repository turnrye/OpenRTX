/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_SMSPACKET_H
#define P25_SMSPACKET_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * Build the data-payload octets of a P25 text message: the SNDCP + IPv4 +
 * UDP + TMS encapsulation that the framer carries as opaque packet data
 * (DHO 14 counting the second header's 12 octets plus the two SNDCP ones).
 *
 * Motorola's Text Messaging Service on UDP port 4007, UCS-2 little-endian
 * encoding; addresses follow the convention of embedding the 24-bit radio
 * IDs in the low octets of a 10.x.y.z private address. The UDP checksum is
 * transmitted as zero, which IPv4 permits.
 *
 * @param msg:     UTF-8 message text (need not be NUL-terminated).
 * @param msgLen:  Length of msg in bytes.
 * @param buffer:  Output buffer for the encapsulated payload.
 * @param capacity: Size of buffer.
 * @param srcId:   Source radio ID.
 * @param dstId:   Destination radio ID or P25_BROADCAST_LLID.
 * @return Number of octets written, 0 if the text does not fit or is not
 *         representable in UCS-2.
 */
size_t smsPacket_format(const char *msg, size_t msgLen, uint8_t *buffer,
                        size_t capacity, uint32_t srcId, uint32_t dstId);

/**
 * Extract the text of a received packet payload: parses the IPv4 + UDP +
 * TMS stack permissively (lengths trusted only for bounds, ports not
 * filtered) and converts UCS-2 little-endian to UTF-8.
 *
 * @param payload: Packet payload octets, as reassembled by the deframer.
 * @param len:     Payload length.
 * @param out:     Output buffer for the UTF-8 text.
 * @param outCap:  Size of out. Longer texts are truncated at character
 *                 boundaries.
 * @return Number of UTF-8 bytes written (0: no parsable TMS message).
 */
size_t smsPacket_getText(const uint8_t *payload, size_t len, char *out,
                         size_t outCap);

} // namespace P25

#endif /* P25_SMSPACKET_H */
