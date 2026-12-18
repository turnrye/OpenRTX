/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/SmsPacket.hpp"
#include "protocols/P25/p25.h"
#include <cstring>

#ifdef CONFIG_P25

using namespace P25;

static constexpr uint16_t TMS_PORT = 4007;
static constexpr size_t SNDCP_BYTES = 2;
static constexpr size_t IP_BYTES = 20;
static constexpr size_t UDP_BYTES = 8;
// TMS: PDU length, first header, address length, sequence/encoding pair.
static constexpr size_t TMS_HEAD_BYTES = 6;
static constexpr uint8_t TMS_ENC_UCS2LE = 0x04;

static uint16_t ipChecksum(const uint8_t *ip, size_t octets)
{
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < octets; i += 2)
        sum += (static_cast<uint32_t>(ip[i]) << 8) | ip[i + 1];
    if (octets & 1U)
        sum += static_cast<uint32_t>(ip[octets - 1]) << 8;
    while (sum >> 16)
        sum = (sum & 0xFFFFU) + (sum >> 16);
    return static_cast<uint16_t>(~sum & 0xFFFFU);
}

/**
 * UTF-8 to UCS-2 (BMP only). Returns the number of UCS-2 code units, or 0
 * on malformed input or a code point beyond the BMP.
 */
static size_t utf8ToUcs2(const char *msg, size_t msgLen, uint8_t *out,
                         size_t outUnitsMax)
{
    size_t units = 0;
    size_t i = 0;
    while (i < msgLen) {
        uint8_t c = static_cast<uint8_t>(msg[i]);
        uint32_t cp;
        size_t need;
        if (c < 0x80U) {
            cp = c;
            need = 1;
        } else if ((c & 0xE0U) == 0xC0U) {
            cp = c & 0x1FU;
            need = 2;
        } else if ((c & 0xF0U) == 0xE0U) {
            cp = c & 0x0FU;
            need = 3;
        } else {
            return 0; // 4-byte sequence: outside UCS-2
        }
        if (i + need > msgLen)
            return 0;
        for (size_t k = 1; k < need; k++) {
            uint8_t cc = static_cast<uint8_t>(msg[i + k]);
            if ((cc & 0xC0U) != 0x80U)
                return 0;
            cp = (cp << 6) | (cc & 0x3FU);
        }
        if ((cp < 0x20U && cp != '\t' && cp != '\n') || cp > 0xFFFFU)
            return 0;
        if (units >= outUnitsMax)
            return 0;
        out[units * 2] = static_cast<uint8_t>(cp & 0xFFU);
        out[units * 2 + 1] = static_cast<uint8_t>(cp >> 8);
        units += 1;
        i += need;
    }
    return units;
}

static void write16(uint8_t *p, uint16_t v)
{
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v & 0xFFU);
}

size_t P25::smsPacket_format(const char *msg, size_t msgLen, uint8_t *buffer,
                             size_t capacity, uint32_t srcId, uint32_t dstId)
{
    const size_t fixed = SNDCP_BYTES + IP_BYTES + UDP_BYTES + TMS_HEAD_BYTES;
    if ((msg == nullptr) || (buffer == nullptr) || (msgLen == 0)
        || (capacity < fixed))
        return 0;
    if (msgLen > (capacity - fixed) / 2)
        return 0;

    const size_t tmsBase = SNDCP_BYTES + IP_BYTES + UDP_BYTES;
    const size_t units = utf8ToUcs2(msg, msgLen,
                                    buffer + tmsBase + TMS_HEAD_BYTES,
                                    (capacity - tmsBase - TMS_HEAD_BYTES) / 2);
    if (units == 0)
        return 0;

    const uint16_t tmsLen =
        static_cast<uint16_t>(1 + 1 + 2 + 2 * units); // after length field
    const uint16_t udpLen =
        static_cast<uint16_t>(UDP_BYTES + TMS_HEAD_BYTES + 2 * units);
    const uint16_t ipLen = static_cast<uint16_t>(IP_BYTES + udpLen);

    // SNDCP (TIA-102.BAAM): NICTI and Td at zero — a best-effort field on
    // conventional channels, receivers ignore it.
    buffer[0] = 0x00;
    buffer[1] = 0x00;

    // IPv4.
    uint8_t *ip = buffer + SNDCP_BYTES;
    memset(ip, 0, IP_BYTES);
    ip[0] = 0x45;
    write16(ip + 2, ipLen);
    ip[5] = 64;     // TTL
    ip[9] = 17;     // UDP
    ip[12] = 0x0AU; // 10.<srcId24>, the embedded-ID convention
    ip[13] = static_cast<uint8_t>(srcId >> 16);
    ip[14] = static_cast<uint8_t>(srcId >> 8);
    ip[15] = static_cast<uint8_t>(srcId);
    ip[16] = 0x0AU; // 10.<dstId24>
    ip[17] = static_cast<uint8_t>(dstId >> 16);
    ip[18] = static_cast<uint8_t>(dstId >> 8);
    ip[19] = static_cast<uint8_t>(dstId);
    write16(ip + 10, ipChecksum(ip, IP_BYTES));

    // UDP, port 4007 both sides; checksum zero is legal in IPv4.
    uint8_t *udp = ip + IP_BYTES;
    write16(udp, TMS_PORT);
    write16(udp + 2, TMS_PORT);
    write16(udp + 4, udpLen);
    write16(udp + 6, 0);

    // TMS PDU: simple text, no address option, sequence 0, UCS-2 LE.
    uint8_t *tms = udp + UDP_BYTES;
    write16(tms, tmsLen);
    tms[2] = 0x00;           // first header: simple text, no more
    tms[3] = 0x00;           // address length: none
    tms[4] = 0x80;           // sequence low 5 bits + more byte flag
    tms[5] = TMS_ENC_UCS2LE; // second byte: sequence high + encoding

    return tmsBase + TMS_HEAD_BYTES + 2 * units;
}

size_t P25::smsPacket_getText(const uint8_t *payload, size_t len, char *out,
                              size_t outCap)
{
    if ((payload == nullptr) || (out == nullptr) || (outCap == 0)
        || (len < SNDCP_BYTES + IP_BYTES + UDP_BYTES + TMS_HEAD_BYTES))
        return 0;

    // IPv4 (after the two SNDCP octets).
    if ((payload[SNDCP_BYTES] >> 4) != 4)
        return 0;
    const size_t ihl = static_cast<size_t>(payload[SNDCP_BYTES] & 0x0FU) * 4;
    if ((ihl < IP_BYTES) || (len < SNDCP_BYTES + ihl + UDP_BYTES))
        return 0;
    if (payload[SNDCP_BYTES + 9] != 17)
        return 0;
    const uint8_t *udp = payload + SNDCP_BYTES + ihl;

    // UDP: lengths trusted only as bounds; ports not filtered.
    const size_t udpDataLen = (static_cast<size_t>(udp[4]) << 8) | udp[5];
    size_t region = len - SNDCP_BYTES - ihl - UDP_BYTES;
    if ((udpDataLen >= UDP_BYTES) && (udpDataLen - UDP_BYTES < region))
        region = udpDataLen - UDP_BYTES;

    // TMS: skip address option and additional headers, then the sequence
    // / encoding fields. Follows the field-observed layout (dsd-fme,
    // ok-dmrlib): [len16][hdr][adl][more headers...][sn][enc?][text].
    const uint8_t *tms = udp + UDP_BYTES;
    size_t p = 2; // past the PDU length
    if (region < p + 3)
        return 0;
    p += 1; // first header
    const uint8_t adl = tms[p];
    if (adl != 0) {
        if (region < p + adl)
            return 0;
        p += adl; // the length counts itself
    } else {
        p += 1;   // the zero length octet still occupies one octet
    }
    // v1: no optional continuation headers are parsed (their has-more
    // marker is indistinguishable from the sequence field's encoding
    // flag); the sequence octet follows the address directly.
    if (p + 1 >= region)
        return 0; // no room for the encoding field
    uint8_t encoding = 0;
    if ((tms[p] & 0x80U) != 0) {
        if (p + 1 >= region)
            return 0;
        encoding = tms[p + 1] & 0x1FU;
        p += 2;
    } else {
        p += 1;
        encoding = TMS_ENC_UCS2LE; // no encoding field: assume UCS-2
    }
    if ((encoding != TMS_ENC_UCS2LE) && (encoding != 0x00U))
        return 0;

    // UCS-2 LE to UTF-8, BMP.
    size_t outLen = 0;
    for (; p + 1 < region; p += 2) {
        const uint32_t cp = tms[p] | (static_cast<uint32_t>(tms[p + 1]) << 8);
        if (cp == 0)
            break;
        size_t need = (cp < 0x800U) ? ((cp < 0x80U) ? 1 : 2) : 3;
        if (outLen + need >= outCap)
            break;
        if (need == 1) {
            out[outLen++] = static_cast<char>(cp);
        } else if (need == 2) {
            out[outLen++] = static_cast<char>(0xC0U | (cp >> 6));
            out[outLen++] = static_cast<char>(0x80U | (cp & 0x3FU));
        } else {
            out[outLen++] = static_cast<char>(0xE0U | (cp >> 12));
            out[outLen++] = static_cast<char>(0x80U | ((cp >> 6) & 0x3FU));
            out[outLen++] = static_cast<char>(0x80U | (cp & 0x3FU));
        }
    }
    out[outLen] = '\0';
    return outLen;
}

#endif /* CONFIG_P25 */
