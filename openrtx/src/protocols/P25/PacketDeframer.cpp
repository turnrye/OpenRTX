/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/PacketDeframer.hpp"
#include "protocols/P25/DataTrellis.hpp"
#include "core/crc.h"
#include "protocols/P25/PduHeader.hpp"
#include "protocols/P25/p25.h"
#include <cerrno>
#include <cstring>

#ifdef CONFIG_P25

using namespace P25;

int PacketDeframer::init(uint8_t *buffer, size_t capacity)
{
    if ((buffer == nullptr) || (capacity == 0))
        return -EINVAL;

    this->buffer = buffer;
    this->capacity = capacity;
    reset();
    return 0;
}

void PacketDeframer::reset()
{
    state = State::HEADER;
    blocksLeft = 0;
    pad = 0;
    written = 0;
    payloadLen = 0;
    crcState = crc32Init();
    memset(tail, 0, sizeof(tail));
    src = 0;
    dst = 0;
}

void PacketDeframer::pushTail(const uint8_t *block, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        tail[0] = tail[1];
        tail[1] = tail[2];
        tail[2] = tail[3];
        tail[3] = block[i];
    }
}

DeframerResult PacketDeframer::pushBlock(const uint8_t *info)
{
    if (buffer == nullptr)
        return DeframerResult::ERR_INVALID_FRAME;

    if (state == State::HEADER) {
        PduHeader hdr;
        if (!PduHeader::decode(info, hdr))
            return DeframerResult::ERR_INVALID_FRAME;
        // v1 scope: unconfirmed delivery only.
        if (hdr.confirmed() || hdr.btf == 0)
            return DeframerResult::ERR_INVALID_FRAME;

        // With enhanced addressing the second header is the first data
        // block (BAAA-A 6.7): counted in blocks to follow, not payload.
        const bool ea = (hdr.sap == PduHeader::SAP_EA);
        const size_t region = 12UL * hdr.btf;
        const size_t overhead = (ea ? PDU_INFO_BYTES : 0UL) + 4UL + hdr.poc;
        if (region <= overhead)
            return DeframerResult::ERR_OVERFLOW;
        const size_t plen = region - overhead;
        if (plen > capacity)
            return DeframerResult::ERR_OVERFLOW;

        if (hdr.sap == PduHeader::SAP_ENCRYPTED)
            return DeframerResult::ERR_ENCRYPTED;

        payloadLen = plen;
        pad = hdr.poc;
        blocksLeft = hdr.btf;
        dst = hdr.llid;
        state = ea ? State::SECOND_HEADER : State::DATA;
        return blocksLeft ? DeframerResult::IN_PROGRESS :
                            DeframerResult::ERR_INVALID_FRAME;
    }

    if (state == State::SECOND_HEADER) {
        // The second header carries the source address. It is data octets
        // 0-11, inside the packet CRC, but not payload (BAAA-A 6.7).
        PduHeader sh;
        if (!PduHeader::decode(info, sh) || sh.outbound)
            return DeframerResult::ERR_INVALID_FRAME;
        if (sh.sap == PduHeader::SAP_ENCRYPTED)
            return DeframerResult::ERR_ENCRYPTED;
        src = sh.llid;
        crcState = crc_32Msb(crcState, info, PDU_INFO_BYTES);
        blocksLeft -= 1;
        state = State::DATA;
        return DeframerResult::IN_PROGRESS;
    }

    // Data block: keep the packet CRC running over data + pad (never the
    // CRC octets themselves, 5.3.3), copy the payload octets (the pad and
    // CRC beyond them are only tracked in the tail window), and finish on
    // the last block.
    size_t keep = 0;
    if (written < payloadLen) {
        keep = payloadLen - written;
        if (keep > 12)
            keep = 12;
        memcpy(buffer + written, info, keep);
        written += keep;
    }
    const bool last = (blocksLeft == 1);
    crcState = crc_32Msb(crcState, info, last ? 8 : 12);
    pushTail(info, 12);

    blocksLeft = last ? 0 : blocksLeft - 1;
    if (blocksLeft != 0)
        return DeframerResult::IN_PROGRESS;

    const uint32_t expected = (static_cast<uint32_t>(tail[0]) << 24)
                            | (static_cast<uint32_t>(tail[1]) << 16)
                            | (static_cast<uint32_t>(tail[2]) << 8) | tail[3];
    if (crc32Final(crcState) != expected) {
        written = 0;
        return DeframerResult::ERR_CRC;
    }
    rxCrc = expected;
    return DeframerResult::COMPLETE;
}

#endif /* CONFIG_P25 */
