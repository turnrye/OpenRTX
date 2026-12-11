/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_DATAHEADER_H
#define DMR_DATAHEADER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Length of a data header as the baseband hands it over: the 10 octets of the
 * header and its 2-octet CRC, ETSI TS 102 361-1 clause 9.2 (page 92). The chip
 * removes the BPTC(196,96) code, so this is the decoded block.
 */
#define DMR_DATA_HEADER_LENGTH 12

/**
 * Length of the proprietary data a proprietary header carries, P_HEAD, ETSI TS
 * 102 361-1 table 9.17 (page 95).
 */
#define DMR_DATA_MF_LENGTH 8

/**
 * Data packet format, DPF, ETSI TS 102 361-1 clause 9.3.17, table 9.30 (page
 * 102). It tells the headers apart.
 */
enum dmrDataFormat {
    DMR_DPF_UDT = 0x0,         ///< Unified data transport, UDT_HEAD.
    DMR_DPF_RESPONSE = 0x1,    ///< Response to confirmed data, C_RHEAD.
    DMR_DPF_UNCONFIRMED = 0x2, ///< Unconfirmed data, U_HEAD.
    DMR_DPF_CONFIRMED = 0x3,   ///< Confirmed data, C_HEAD.
    DMR_DPF_DEFINED = 0xD,     ///< Defined short data, DD_HEAD.
    DMR_DPF_RAW = 0xE,         ///< Raw or status/precoded short data.
    DMR_DPF_PROPRIETARY = 0xF, ///< Proprietary header, P_HEAD.
};

/**
 * Service access point, SAP, ETSI TS 102 361-1 clause 9.3.18, table 9.31 (page
 * 103): what the user data of a packet is.
 */
enum dmrDataSap {
    DMR_SAP_UDT = 0x0,         ///< Unified data transport.
    DMR_SAP_TCP_HC = 0x2,      ///< TCP/IP, header compressed.
    DMR_SAP_UDP_HC = 0x3,      ///< UDP/IP, header compressed.
    DMR_SAP_IP = 0x4,          ///< IP packet data.
    DMR_SAP_ARP = 0x5,         ///< Address resolution protocol.
    DMR_SAP_PROPRIETARY = 0x9, ///< Proprietary packet data.
    DMR_SAP_SHORT_DATA = 0xA,  ///< Short data.
};

/**
 * Response class, ETSI TS 102 361-1 clause 8.2.2.3, table 8.3 (page 86).
 */
enum dmrResponseClass {
    DMR_RESPONSE_ACK = 0,  ///< Every block received.
    DMR_RESPONSE_NACK = 1, ///< The packet was rejected; the type says why.
    DMR_RESPONSE_SACK = 2, ///< Resend the blocks the response data lists.
};

/**
 * Response type of a negative acknowledgement, ETSI TS 102 361-1 table 8.3
 * (page 86). An acknowledgement has type DMR_ACK_TYPE, a selective one 0.
 */
enum dmrResponseType {
    DMR_NACK_ILLEGAL_FORMAT = 0, ///< Illegal format.
    DMR_NACK_PACKET_CRC = 1,     ///< The message CRC failed.
    DMR_NACK_MEMORY_FULL = 2,    ///< The recipient has no room.
    DMR_NACK_FSN = 3,            ///< Fragment sequence number out of order.
    DMR_NACK_UNDELIVERABLE = 4,  ///< Undeliverable.
    DMR_NACK_SEQUENCE = 5,       ///< N(S) out of sequence.
    DMR_NACK_INVALID_USER = 6,   ///< The system disallows the user.
};

/** Response type of an acknowledgement, ETSI TS 102 361-1 table 8.3. */
#define DMR_ACK_TYPE 1

/**
 * Defined data formats, DD, ETSI TS 102 361-1 clause 9.3.38, table 9.50 (page
 * 108). ISO 8859 parts 2 to 16 run on from DMR_DD_ISO8859_1 in table order.
 */
enum dmrDefinedFormat {
    DMR_DD_BINARY = 0x00,     ///< Binary.
    DMR_DD_BCD = 0x01,        ///< Binary coded decimal digits.
    DMR_DD_7BIT = 0x02,       ///< 7-bit characters.
    DMR_DD_ISO8859_1 = 0x03,  ///< ISO 8859-1, Latin-1.
    DMR_DD_ISO8859_16 = 0x11, ///< ISO 8859-16, last of the 8-bit sets.
    DMR_DD_UTF8 = 0x12,       ///< UTF-8.
    DMR_DD_UTF16 = 0x13,      ///< UTF-16, byte order mark or big endian.
    DMR_DD_UTF16BE = 0x14,    ///< UTF-16, big endian.
    DMR_DD_UTF16LE = 0x15,    ///< UTF-16, little endian.
    DMR_DD_UTF32 = 0x16,      ///< UTF-32, byte order mark or big endian.
    DMR_DD_UTF32BE = 0x17,    ///< UTF-32, big endian.
    DMR_DD_UTF32LE = 0x18,    ///< UTF-32, little endian.
};

/**
 * A data header of any format, ETSI TS 102 361-1 clauses 8.2.1 and 9.2 (pages
 * 75 to 97). Each format uses some of the fields; the others are zero.
 *
 * - Unconfirmed and confirmed, U_HEAD and C_HEAD: addresses, SAP, blocks, pad
 *   octets, full message, fragment sequence number; confirmed adds the send
 *   sequence number and the resynchronize flag. The header compression flag
 *   is carried in both.
 * - Response, C_RHEAD: addresses, SAP, blocks, class, type and status.
 * - Defined and raw short data, DD_HEAD and R_HEAD: addresses, SAP, blocks
 *   (the appended blocks), SARQ, full message, bit padding; defined data adds
 *   its format, raw data its ports.
 * - Status/precoded short data, SP_HEAD: raw short data with no blocks; the
 *   ports and the 10-bit status code.
 * - Proprietary, P_HEAD: SAP, manufacturer ID and data.
 */
struct dmrDataHeader {
    uint32_t dstId;                     ///< Destination, a group or a unit.
    uint32_t srcId;                     ///< Source unit.
    uint16_t status;                    ///< Status/precoded code, 10 bits.
    uint8_t format;                     ///< An enum dmrDataFormat.
    uint8_t sap;                        ///< An enum dmrDataSap.
    uint8_t blocks;                     ///< Blocks to follow or appended.
    uint8_t padOctets;                  ///< Pad octet count, POC.
    uint8_t bitPadding;                 ///< Short data: pad bits.
    uint8_t sendSeq;                    ///< Send sequence number, N(S).
    uint8_t fsn;                        ///< Fragment sequence number.
    uint8_t respClass;                  ///< An enum dmrResponseClass.
    uint8_t respType;                   ///< Response type.
    uint8_t respStatus;                 ///< Response status.
    uint8_t srcPort;                    ///< Short data source port.
    uint8_t dstPort;                    ///< Short data destination port.
    uint8_t ddFormat;                   ///< An enum dmrDefinedFormat.
    uint8_t mfid;                       ///< Manufacturer ID.
    uint8_t mfData[DMR_DATA_MF_LENGTH]; ///< Manufacturer data.
    // clang-format off: it breaks the alignment of the bitfield
    uint8_t group       : 1,            ///< Destination is a group.
            response    : 1,            ///< Response requested, A.
            compressed  : 1,            ///< Header compression, HC.
            fullMessage : 1,            ///< Full message, F.
            resync      : 1,            ///< Resynchronize, S.
            sarq        : 1,            ///< Selective retry requested.
            _reserved   : 2;
    // clang-format on
};

/**
 * Read a data header received from the baseband. The CRC is checked with the
 * data header mask, ETSI TS 102 361-1 clauses B.3.8 and B.3.12 (pages 139 and
 * 143).
 *
 * @param octets: the header, DMR_DATA_HEADER_LENGTH octets.
 * @param header: destination for the fields.
 * @return 0 on success, -EBADMSG if the CRC fails, -ENOTSUP for a unified
 * data transport header or a reserved format; the header is untouched on
 * failure.
 */
int dmrDataHeader_parse(const uint8_t *octets, struct dmrDataHeader *header);

/**
 * Build a data header from its fields, CRC included, as handed to a baseband
 * that leaves the CRC to software. A baseband that adds the CRC itself takes
 * the first 10 octets only.
 *
 * @param header: the fields; those the format does not carry are ignored.
 * @param octets: destination, DMR_DATA_HEADER_LENGTH octets.
 * @return 0 on success, -ENOTSUP for a format that cannot be built.
 */
int dmrDataHeader_build(const struct dmrDataHeader *header, uint8_t *octets);

/**
 * Tell whether the blocks after a header carry a serial number and a CRC-9
 * each, as confirmed data blocks do: those of a confirmed header, and those
 * of short data that asks for a response, ETSI TS 102 361-3 clauses 6.1.2
 * and 6.2.2 (page 36).
 *
 * @param header: the first header of the packet.
 * @return true for confirmed blocks.
 */
bool dmrDataHeader_confirmedBlocks(const struct dmrDataHeader *header);

#ifdef __cplusplus
}
#endif

#endif /* DMR_DATAHEADER_H */
