/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/PacketFramer.hpp"
#include "protocols/P25/DataTrellis.hpp"
#include "core/crc.h"
#include "protocols/P25/PduHeader.hpp"
#include <cstring>

#ifdef CONFIG_P25

using namespace P25;

/**
 * Encode the second header (BAAA-A 6.7): source address, message SAP, I/O
 * cleared, octets 6-9 unused.
 *
 * @param out: 12-octet block.
 * @param srcId: source address.
 */
static void encodeSecondHeader(uint8_t *out, uint32_t srcId)
{
    PduHeader hdr;
    hdr.sap = P25_PACKET_DATA_SAP;
    hdr.llid = srcId;
    hdr.outbound = false;
    hdr.fmf = false;
    hdr.encode(out);
}

bool PacketFramer::init(const uint8_t *buffer, size_t len, uint32_t srcId,
                        uint32_t dstId, uint8_t dho)
{
    if ((buffer == nullptr) || (len == 0) || (len > P25_MAX_PACKET_DATA)
        || (dho > 63))
        return false;

    // Data region (BAAA-A 6.7, figure 6-9): the second header is data
    // octets 0-11, then the payload, pad to the next block boundary and the
    // packet CRC. Blocks to follow counts every block after the header.
    const size_t region = PDU_INFO_BYTES + len + 4;
    const size_t blocks = (region + 11) / 12;
    if (blocks > 0x7FU)
        return false;

    data = buffer;
    dataLen = len;
    src = srcId;
    dst = dstId;
    dataHdrOffset = dho;
    btf = static_cast<uint8_t>(blocks);
    pad = static_cast<uint8_t>(blocks * 12 - region);
    index = 0;

    // CRC over "all of the data octets ... and pad", the second header
    // included: pad before CRC, CRC itself excluded (5.3.3).  The
    // transmitted field is the complemented remainder (p25craft crc_32
    // applies the same ^0xFFFFFFFF).
    uint8_t second[PDU_INFO_BYTES];
    encodeSecondHeader(second, src);
    crc = crc_32Msb(crc32Init(), second, sizeof(second));
    crc = crc_32Msb(crc, data, dataLen);
    if (pad != 0) {
        const uint8_t zeros[11] = { 0 };
        crc = crc_32Msb(crc, zeros, pad);
    }
    crc = crc32Final(crc);

    return true;
}

bool PacketFramer::nextBlock(uint8_t *out)
{
    PduHeader hdr;

    if (index == 0) {
        // Header block: destination address, enhanced addressing SAP.
        hdr.sap = P25_EA_SAP;
        hdr.llid = dst;
        hdr.outbound = true;
        hdr.fmf = true;
        hdr.btf = btf;
        hdr.poc = pad;
        hdr.dho = dataHdrOffset;
        hdr.encode(out);
    } else if (index == 1) {
        encodeSecondHeader(out, src);
    } else {
        // Data block k out of the region data || pad(zeros) || CRC32.
        size_t off = (static_cast<size_t>(index) - 2) * 12;
        for (size_t i = 0; i < 12; i++, off++) {
            if (off < dataLen)
                out[i] = data[off];
            else if (off < dataLen + pad)
                out[i] = 0;
            else {
                const unsigned shift = (dataLen + pad + 3 - off) * 8;
                out[i] = static_cast<uint8_t>(crc >> shift);
            }
        }
    }

    index += 1;
    return index >= static_cast<unsigned>(totalBlocks());
}

#endif /* CONFIG_P25 */
