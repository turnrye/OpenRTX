/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/DataHeader.h"
#include "core/crc.h"
#include <errno.h>
#include <string.h>

/*
 * The header CRC is the CRC-CCITT inverted, ETSI TS 102 361-1 clause B.3.8
 * (page 139), then masked for a data header, clause B.3.12, table B.21 (page
 * 143). It covers the first 10 octets and follows them, most significant
 * octet first.
 */
#define HEADER_CRC_INVERT 0xFFFF
#define HEADER_CRC_MASK 0xCCCC
#define HEADER_BODY 10

/*
 * Octet 0 of every header but the proprietary one, figures 8.3 to 8.10 (pages
 * 76 to 79): the G/I and A flags, then a format-dependent bit or two, then
 * the DPF. Octet 1 holds the SAP in its high nibble.
 */
#define OCT0_GROUP 0x80
#define OCT0_RESPONSE 0x40
#define OCT0_COMPRESSED 0x20
#define OCT0_POC_MSB 0x10
#define OCT0_AB_SHIFT 4
#define OCT0_AB_MASK 0x03
#define DPF_MASK 0x0F
#define SAP_SHIFT 4
#define LOW_NIBBLE 0x0F
#define NIBBLE_BITS 4

/* Octet 8 of U_HEAD, C_HEAD and C_RHEAD: full message flag and the BF. */
#define OCT8_FULL 0x80
#define OCT8_BF_MASK 0x7F

/* Octet 9 of C_HEAD: resynchronize, N(S) and FSN; U_HEAD has the FSN only. */
#define OCT9_RESYNC 0x80
#define OCT9_NS_SHIFT 4
#define OCT9_NS_MASK 0x07
#define FSN_MASK 0x0F

/* Octet 9 of C_RHEAD: class, type and status, figure 8.5 (page 77). */
#define RESP_CLASS_SHIFT 6
#define RESP_CLASS_MASK 0x03
#define RESP_TYPE_SHIFT 3
#define RESP_TYPE_MASK 0x07
#define RESP_STATUS_MASK 0x07

/*
 * Octet 8 of the short data headers, figures 8.7 to 8.9: R_HEAD and SP_HEAD
 * give the source and destination ports, 3 bits each; DD_HEAD the 6-bit
 * format. R_HEAD and DD_HEAD end with the SARQ and F flags; SP_HEAD with the
 * top 2 bits of its 10-bit code.
 */
#define OCT8_SP_SHIFT 5
#define OCT8_DP_SHIFT 2
#define PORT_MASK 0x07
#define OCT8_DD_SHIFT 2
#define DD_MASK 0x3F
#define OCT8_SARQ 0x02
#define OCT8_SHORT_FULL 0x01
#define SP_CODE_MSB_MASK 0x03
#define SP_CODE_MASK 0x3FF
#define BYTE_BITS 8
#define AB_MASK 0x3F

/* Header formats a 4-bit DPF can take, for the table of parsers. */
#define DPF_COUNT 16

static uint32_t readId(const uint8_t *octets)
{
    return ((uint32_t)octets[0] << 16) | ((uint32_t)octets[1] << 8) | octets[2];
}

static void writeId(uint8_t *octets, const uint32_t id)
{
    octets[0] = (id >> 16) & 0xFF;
    octets[1] = (id >> 8) & 0xFF;
    octets[2] = id & 0xFF;
}

static uint16_t headerCrc(const uint8_t *octets)
{
    return crc_ccitt(octets, HEADER_BODY) ^ HEADER_CRC_INVERT ^ HEADER_CRC_MASK;
}

/* Fields every addressed header shares: flags, SAP and both addresses. */
static void parseAddressed(const uint8_t *o, struct dmrDataHeader *h)
{
    h->group = (o[0] & OCT0_GROUP) != 0;
    h->response = (o[0] & OCT0_RESPONSE) != 0;
    h->sap = o[1] >> SAP_SHIFT;
    h->dstId = readId(&o[2]);
    h->srcId = readId(&o[5]);
}

static void buildAddressed(const struct dmrDataHeader *h, uint8_t *o)
{
    o[0] = (h->group ? OCT0_GROUP : 0) | (h->response ? OCT0_RESPONSE : 0)
         | (h->format & DPF_MASK);
    o[1] = (h->sap & LOW_NIBBLE) << SAP_SHIFT;
    writeId(&o[2], h->dstId);
    writeId(&o[5], h->srcId);
}

/* U_HEAD and C_HEAD, figures 8.3 and 8.4 (pages 76 and 77). */
static void parsePacket(const uint8_t *o, struct dmrDataHeader *h)
{
    h->compressed = (o[0] & OCT0_COMPRESSED) != 0;
    h->padOctets = (o[0] & OCT0_POC_MSB) | (o[1] & LOW_NIBBLE);
    h->fullMessage = (o[8] & OCT8_FULL) != 0;
    h->blocks = o[8] & OCT8_BF_MASK;
    h->fsn = o[9] & FSN_MASK;
    if (h->format == DMR_DPF_CONFIRMED) {
        h->resync = (o[9] & OCT9_RESYNC) != 0;
        h->sendSeq = (o[9] >> OCT9_NS_SHIFT) & OCT9_NS_MASK;
    }
}

static void buildPacket(const struct dmrDataHeader *h, uint8_t *o)
{
    o[0] |= (h->compressed ? OCT0_COMPRESSED : 0)
          | (h->padOctets & OCT0_POC_MSB);
    o[1] |= h->padOctets & LOW_NIBBLE;
    o[8] = (h->fullMessage ? OCT8_FULL : 0) | (h->blocks & OCT8_BF_MASK);
    o[9] = h->fsn & FSN_MASK;
    if (h->format == DMR_DPF_CONFIRMED) {
        o[9] |= (h->resync ? OCT9_RESYNC : 0)
              | ((h->sendSeq & OCT9_NS_MASK) << OCT9_NS_SHIFT);
    }
}

/* C_RHEAD, figure 8.5 (page 77). The A flag is always clear. */
static void parseResponse(const uint8_t *o, struct dmrDataHeader *h)
{
    h->padOctets = (o[0] & OCT0_POC_MSB) | (o[1] & LOW_NIBBLE);
    h->blocks = o[8] & OCT8_BF_MASK;
    h->respClass = (o[9] >> RESP_CLASS_SHIFT) & RESP_CLASS_MASK;
    h->respType = (o[9] >> RESP_TYPE_SHIFT) & RESP_TYPE_MASK;
    h->respStatus = o[9] & RESP_STATUS_MASK;
}

static void buildResponse(const struct dmrDataHeader *h, uint8_t *o)
{
    o[0] &= ~(OCT0_GROUP | OCT0_RESPONSE);
    o[0] |= h->padOctets & OCT0_POC_MSB;
    o[1] |= h->padOctets & LOW_NIBBLE;
    o[8] = h->blocks & OCT8_BF_MASK;
    o[9] = ((h->respClass & RESP_CLASS_MASK) << RESP_CLASS_SHIFT)
         | ((h->respType & RESP_TYPE_MASK) << RESP_TYPE_SHIFT)
         | (h->respStatus & RESP_STATUS_MASK);
}

/*
 * DD_HEAD, R_HEAD and SP_HEAD, figures 8.7 to 8.9 (pages 78 and 79). Raw data
 * with no appended blocks is status/precoded data, ETSI TS 102 361-3 clause
 * 6.3.2 (page 37).
 */
static void parseShort(const uint8_t *o, struct dmrDataHeader *h)
{
    h->blocks = (((o[0] >> OCT0_AB_SHIFT) & OCT0_AB_MASK) << NIBBLE_BITS)
              | (o[1] & LOW_NIBBLE);

    if ((h->format == DMR_DPF_RAW) && (h->blocks == 0)) {
        h->srcPort = (o[8] >> OCT8_SP_SHIFT) & PORT_MASK;
        h->dstPort = (o[8] >> OCT8_DP_SHIFT) & PORT_MASK;
        h->status = ((o[8] & SP_CODE_MSB_MASK) << BYTE_BITS) | o[9];
        return;
    }

    if (h->format == DMR_DPF_RAW) {
        h->srcPort = (o[8] >> OCT8_SP_SHIFT) & PORT_MASK;
        h->dstPort = (o[8] >> OCT8_DP_SHIFT) & PORT_MASK;
    } else {
        h->ddFormat = (o[8] >> OCT8_DD_SHIFT) & DD_MASK;
    }

    h->sarq = (o[8] & OCT8_SARQ) != 0;
    h->fullMessage = (o[8] & OCT8_SHORT_FULL) != 0;
    h->bitPadding = o[9];
}

static void buildShort(const struct dmrDataHeader *h, uint8_t *o)
{
    uint8_t blocks = h->blocks & AB_MASK;

    o[0] |= (blocks >> NIBBLE_BITS) << OCT0_AB_SHIFT;
    o[1] |= blocks & LOW_NIBBLE;

    if ((h->format == DMR_DPF_RAW) && (blocks == 0)) {
        o[8] = ((h->srcPort & PORT_MASK) << OCT8_SP_SHIFT)
             | ((h->dstPort & PORT_MASK) << OCT8_DP_SHIFT)
             | ((h->status & SP_CODE_MASK) >> BYTE_BITS);
        o[9] = h->status & 0xFF;
        return;
    }

    if (h->format == DMR_DPF_RAW) {
        o[8] = ((h->srcPort & PORT_MASK) << OCT8_SP_SHIFT)
             | ((h->dstPort & PORT_MASK) << OCT8_DP_SHIFT);
    } else {
        o[8] = (h->ddFormat & DD_MASK) << OCT8_DD_SHIFT;
    }

    o[8] |= (h->sarq ? OCT8_SARQ : 0) | (h->fullMessage ? OCT8_SHORT_FULL : 0);
    o[9] = h->bitPadding;
}

/*
 * P_HEAD, table 9.17 (page 95): the SAP comes first here, then the DPF, the
 * manufacturer ID and 8 octets of manufacturer data.
 */
static void parseProprietary(const uint8_t *o, struct dmrDataHeader *h)
{
    h->sap = o[0] >> SAP_SHIFT;
    h->mfid = o[1];
    memcpy(h->mfData, &o[2], DMR_DATA_MF_LENGTH);
}

static void buildProprietary(const struct dmrDataHeader *h, uint8_t *o)
{
    o[0] = ((h->sap & LOW_NIBBLE) << SAP_SHIFT) | DMR_DPF_PROPRIETARY;
    o[1] = h->mfid;
    memcpy(&o[2], h->mfData, DMR_DATA_MF_LENGTH);
}

/* Formats that have no addresses: their octets 0 and 1 are their own. */
static bool addressed(const uint8_t format)
{
    return format != DMR_DPF_PROPRIETARY;
}

struct header_ops {
    void (*parse)(const uint8_t *o, struct dmrDataHeader *h);
    void (*build)(const struct dmrDataHeader *h, uint8_t *o);
};

static const struct header_ops headerOps[DPF_COUNT] = {
    [DMR_DPF_RESPONSE] = { .parse = parseResponse, .build = buildResponse },
    [DMR_DPF_UNCONFIRMED] = { .parse = parsePacket, .build = buildPacket },
    [DMR_DPF_CONFIRMED] = { .parse = parsePacket, .build = buildPacket },
    [DMR_DPF_DEFINED] = { .parse = parseShort, .build = buildShort },
    [DMR_DPF_RAW] = { .parse = parseShort, .build = buildShort },
    [DMR_DPF_PROPRIETARY] = { .parse = parseProprietary,
                              .build = buildProprietary },
};

int dmrDataHeader_parse(const uint8_t *octets, struct dmrDataHeader *header)
{
    uint16_t sent = ((uint16_t)octets[HEADER_BODY] << BYTE_BITS)
                  | octets[HEADER_BODY + 1];
    uint8_t format = octets[0] & DPF_MASK;
    struct dmrDataHeader h;

    if (headerCrc(octets) != sent)
        return -EBADMSG;

    if (headerOps[format].parse == NULL)
        return -ENOTSUP;

    memset(&h, 0, sizeof(h));
    h.format = format;
    if (addressed(format))
        parseAddressed(octets, &h);

    headerOps[format].parse(octets, &h);
    *header = h;

    return 0;
}

int dmrDataHeader_build(const struct dmrDataHeader *header, uint8_t *octets)
{
    uint8_t format = header->format & DPF_MASK;
    uint16_t crc;

    if (headerOps[format].build == NULL)
        return -ENOTSUP;

    memset(octets, 0, DMR_DATA_HEADER_LENGTH);
    if (addressed(format))
        buildAddressed(header, octets);

    headerOps[format].build(header, octets);

    crc = headerCrc(octets);
    octets[HEADER_BODY] = crc >> BYTE_BITS;
    octets[HEADER_BODY + 1] = crc & 0xFF;

    return 0;
}

bool dmrDataHeader_confirmedBlocks(const struct dmrDataHeader *header)
{
    switch (header->format) {
        case DMR_DPF_CONFIRMED:
            return true;

        case DMR_DPF_DEFINED:
        case DMR_DPF_RAW:
            return header->response;

        default:
            return false;
    }
}
