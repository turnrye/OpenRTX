/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/PduHeader.hpp"
#include <cstring>

#ifdef CONFIG_P25

using namespace P25;

bool PduHeader::decode(const uint8_t *block, PduHeader &hdr)
{
    uint16_t crc = crcCcitt(block);
    if (crc != (static_cast<uint16_t>((block[10] << 8) | block[11])))
        return false;

    hdr.fmt = block[0] & 0x1FU;
    if ((hdr.fmt != FMT_UNCONFIRMED) && (hdr.fmt != FMT_CONFIRMED))
        return false;

    hdr.outbound = (block[0] & 0x20U) != 0;
    hdr.sap = block[1] & 0x3FU;
    hdr.mfid = block[2];
    hdr.llid = (static_cast<uint32_t>(block[3]) << 16)
             | (static_cast<uint32_t>(block[4]) << 8) | block[5];
    hdr.fmf = (block[6] & 0x80U) != 0;
    hdr.btf = block[6] & 0x7FU;
    hdr.poc = block[7] & 0x1FU;
    hdr.syn = (block[8] >> 7) & 0x01U;
    hdr.ns = (block[8] >> 4) & 0x07U;
    hdr.fsnf = block[8] & 0x0FU;
    hdr.dho = block[9] & 0x3FU;

    return true;
}

void PduHeader::encode(uint8_t *block) const
{
    // Octet 0: reserved 0, A/N implied by the format, I/O, format code.
    block[0] = static_cast<uint8_t>(
        (outbound ? 0x20U : 0U) | (confirmed() ? 0x40U : 0U) | (fmt & 0x1FU));
    block[1] = static_cast<uint8_t>(0xC0U | (sap & 0x3FU));
    block[2] = mfid;
    block[3] = static_cast<uint8_t>((llid >> 16) & 0xFFU);
    block[4] = static_cast<uint8_t>((llid >> 8) & 0xFFU);
    block[5] = static_cast<uint8_t>(llid & 0xFFU);
    block[6] = static_cast<uint8_t>((fmf ? 0x80U : 0U) | (btf & 0x7FU));
    block[7] = poc & 0x1FU;
    block[8] = confirmed() ? static_cast<uint8_t>(((syn & 0x01U) << 7)
                                                  | ((ns & 0x07U) << 4)
                                                  | (fsnf & 0x0FU)) :
                             0U;
    block[9] = dho & 0x3FU;

    uint16_t crc = crcCcitt(block);
    block[10] = static_cast<uint8_t>(crc >> 8);
    block[11] = static_cast<uint8_t>(crc & 0xFFU);
}

size_t PduHeader::unitBlocks() const
{
    // The second header of an unconfirmed packet with enhanced addressing
    // is not counted in its BTF; a confirmed packet carries the source in
    // its first data block (5.7).
    const bool secondHeader = (confirmed() == false) && (sap == SAP_EA);
    return 1 + static_cast<size_t>(btf) + (secondHeader ? 1 : 0);
}

uint16_t PduHeader::crcCcitt(const uint8_t *octets)
{
    // Shift-register form of FM(x) = (x^16 M(x) mod G(x)) + IM(x): the
    // register grows one bit past its 16 usable bits per shift; a feedback
    // on bit 16 or on the message bit subtracts G(x) = x^16 + x^12 + x^5 + 1.
    uint32_t crc = 0;
    for (unsigned i = 0; i < 80; i++) {
        crc <<= 1;
        if (((crc >> 16) ^ ((octets[i >> 3] >> (7 - (i & 7))) & 1U)) & 1U)
            crc ^= 0x1021U;
    }
    return static_cast<uint16_t>((crc & 0xFFFFU) ^ 0xFFFFU);
}

#endif /* CONFIG_P25 */
