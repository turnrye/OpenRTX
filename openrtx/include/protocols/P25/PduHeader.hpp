/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_PDU_HEADER_H
#define P25_PDU_HEADER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * L1LLC packet header block (TIA-102.BAAA-B 5.2, 5.6, 5.7): the 12 octets
 * that open every data packet, and the identically-shaped second header
 * that enhanced addressing inserts as the first data block.
 *
 * Field bit layout (octet 0, MSB first): reserved, A/N, I/O, format[4:0].
 * The reserved bit is written 0 and ignored on read, as every field decoder
 * does; the A/N value is implied by the format code and is not carried
 * separately here.
 */
class PduHeader
{
public:
    static constexpr size_t BYTES = 12;

    static constexpr uint8_t FMT_UNCONFIRMED = 0x15; // %10101, 5.6
    static constexpr uint8_t FMT_CONFIRMED = 0x16;   // %10110, 5.4
    static constexpr uint8_t SAP_EA = 0x1F;          // enhanced addressing, 5.7
    static constexpr uint8_t SAP_ENCRYPTED = 0x01;   // encrypted user data

    uint8_t fmt = FMT_UNCONFIRMED; ///< Format code, bits 4-0 of octet 0
    uint8_t sap = 0;               ///< SAP identifier, bits 5-0 of octet 1
    uint8_t mfid = 0;              ///< Manufacturer ID, octet 2
    uint32_t llid = 0;             ///< Logical link ID, octets 3-5
    bool outbound = true;          ///< I/O: 1 = destination address follows
    bool fmf = true;               ///< Full message flag, bit 7 of octet 6
    uint8_t btf = 0;               ///< Blocks to follow, bits 6-0 of octet 6
    uint8_t poc = 0;               ///< Pad octet count, bits 4-0 of octet 7
    uint8_t syn = 0;               ///< Suppress duplicates (confirmed only)
    uint8_t ns = 0;                ///< Packet sequence number (confirmed only)
    uint8_t fsnf = 0;              ///< Fragment sequence (confirmed only)
    uint8_t dho = 0;               ///< Data header offset, bits 5-0 of octet 9

    bool confirmed() const
    {
        return fmt == FMT_CONFIRMED;
    }

    /**
     * @return the number of blocks in the unit this header opens, the
     * header and the second header of enhanced addressing included.
     */
    size_t unitBlocks() const;

    /**
     * Decode a header block: verifies the CRC and the format code.
     *
     * @param block: 12 octets of header block.
     * @param hdr: Fields of the decoded header, valid on success.
     * @return true if the block decoded (CRC valid, known format).
     */
    static bool decode(const uint8_t *block, PduHeader &hdr);

    /**
     * Encode the fields into a 12-octet header block, CRC included.
     */
    void encode(uint8_t *block) const;

    /**
     * CRC-CCITT of the header block: generator x^16+x^12+x^5+1, initial
     * all-zero computation with a final inversion of the remainder, over
     * the first 80 bits (octets 0-9), MSB of octet 0 first.
     *
     * @param octets: 10 octets of header contents.
     * @return 16-bit CRC.
     */
    static uint16_t crcCcitt(const uint8_t *octets);

private:
    static constexpr size_t CRC_OFFSET = 10; ///< Octets the CRC covers
};

} /* P25 */

#endif /* P25_PDU_HEADER_H */
