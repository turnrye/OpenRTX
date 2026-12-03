/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/DataPacket.h"
#include "core/utils.h"
#include <errno.h>
#include <string.h>

/*
 * A confirmed block opens with its 7-bit serial number and the 9-bit CRC,
 * ETSI TS 102 361-1 figure 8.12 (page 80): octet 0 holds the serial number
 * and the CRC's most significant bit, octet 1 the other 8 bits.
 */
#define CONFIRMED_OVERHEAD 2
#define DBSN_SHIFT 1
#define DBSN_MASK 0x7F
#define DBSN_BITS 7
#define CRC9_MSB 0x01
#define CRC9_TOP 0x100
#define CRC9_MASK 0x1FF
#define BYTE_BITS 8

/*
 * CRC-9, clause B.3.10 (page 141): generator x^9 + x^6 + x^4 + x^3 + 1, zero
 * initial remainder, inverted. Each rate masks it its own way, table B.21
 * (page 143).
 */
#define CRC9_POLY 0x059
#define CRC9_INVERT 0x1FF

/* Message CRC, clause B.3.9 (page 139): x^32 + x^26 + ... + x + 1. */
#define CRC32_POLY 0x04C11DB7UL
#define CRC32_TOP 0x80000000UL

/* Pad octet count is 5 bits wide, bit padding 8 and appended blocks 6. */
#define MAX_POC 31
#define MAX_BIT_PADDING 255
#define MAX_APPENDED 63

/* C_RDATA: 64 retry flags; bit n of octet n / 8 is block n, figure 8.17. */
#define RETRY_FLAGS (DMR_RETRY_FLAGS_LENGTH * BYTE_BITS)
#define FLAG_ALL_SET 0xFF

/* Status of an acknowledgement to short data, ETSI TS 102 361-3 table 6.6. */
#define SHORT_DATA_STATUS 0

/* Block sizes by rate, from the baseband, table 6.1 (page 46). */
static const uint8_t blockLength[] = {
    [DMR_RATE_1_2] = DMR_BLOCK_1_2_LENGTH,
    [DMR_RATE_3_4] = DMR_BLOCK_3_4_LENGTH,
    [DMR_RATE_1] = DMR_BLOCK_1_LENGTH,
};

/* CRC-9 masks by rate, table B.21 (page 143). */
static const uint16_t crc9Mask[] = {
    [DMR_RATE_1_2] = 0x0F0,
    [DMR_RATE_3_4] = 0x1FF,
    [DMR_RATE_1] = 0x10F,
};

static uint16_t crc9Shift(uint16_t reg, const uint8_t bit)
{
    bool feedback = ((reg & CRC9_TOP) != 0) != (bit != 0);

    reg = (reg << 1) & CRC9_MASK;
    if (feedback)
        reg ^= CRC9_POLY;

    return reg;
}

/* CRC-9 over the block data, then the 7 bits of the serial number. */
static uint16_t crc9(const uint8_t *data, const size_t length,
                     const uint8_t dbsn, const enum dmrDataRate rate)
{
    uint16_t reg = 0;

    for (size_t i = 0; i < length; i++) {
        for (int bit = BYTE_BITS - 1; bit >= 0; bit--)
            reg = crc9Shift(reg, (data[i] >> bit) & 1);
    }

    for (int bit = DBSN_BITS - 1; bit >= 0; bit--)
        reg = crc9Shift(reg, (dbsn >> bit) & 1);

    return reg ^ CRC9_INVERT ^ crc9Mask[rate];
}

static uint32_t crc32Byte(uint32_t reg, const uint8_t byte)
{
    reg ^= (uint32_t)byte << (32 - BYTE_BITS);
    for (int bit = 0; bit < BYTE_BITS; bit++)
        reg = (reg & CRC32_TOP) ? (reg << 1) ^ CRC32_POLY : reg << 1;

    return reg;
}

/* Feed octet pairs to the message CRC, the second octet of each first. */
static uint32_t crc32Update(uint32_t reg, const uint8_t *data,
                            const size_t length)
{
    for (size_t i = 0; (i + 1) < length; i += 2) {
        reg = crc32Byte(reg, data[i + 1]);
        reg = crc32Byte(reg, data[i]);
    }

    return reg;
}

static void crc32Write(const uint32_t reg, uint8_t *crc)
{
    for (size_t i = 0; i < DMR_MESSAGE_CRC_LENGTH; i++)
        crc[i] = (reg >> (i * BYTE_BITS)) & 0xFF;
}

void dmrData_messageCrc(const uint8_t *data, const size_t length, uint8_t *crc)
{
    crc32Write(crc32Update(0, data, length), crc);
}

size_t dmrData_blockData(const enum dmrDataRate rate, const bool confirmed)
{
    return blockLength[rate] - (confirmed ? CONFIRMED_OVERHEAD : 0);
}

static bool isShortData(const struct dmrDataHeader *header)
{
    return (header->format == DMR_DPF_DEFINED)
        || (header->format == DMR_DPF_RAW);
}

static bool blockReceived(const struct dmrDataPacket *packet, const size_t n)
{
    return (packet->received[n / BYTE_BITS] >> (n % BYTE_BITS)) & 1;
}

int dmrDataPacket_start(struct dmrDataPacket *packet,
                        const struct dmrDataHeader *header)
{
    memset(packet, 0, sizeof(*packet));

    switch (header->format) {
        case DMR_DPF_UNCONFIRMED:
        case DMR_DPF_CONFIRMED:
        case DMR_DPF_DEFINED:
        case DMR_DPF_RESPONSE:
            break;

        case DMR_DPF_RAW:
            if (header->blocks == 0)
                return -ENOTSUP;
            break;

        default:
            return -ENOTSUP;
    }

    if (header->blocks == 0)
        return -EINVAL;

    packet->header = *header;
    packet->blocks = header->blocks;
    packet->active = 1;

    return 0;
}

int dmrDataPacket_addHeader(struct dmrDataPacket *packet,
                            const struct dmrDataHeader *header)
{
    if ((packet->active == 0) || (packet->arrivals > 0)
        || (packet->hasProprietary != 0) || (packet->blocks <= 1))
        return -EPROTO;

    if (header->format != DMR_DPF_PROPRIETARY)
        return -ENOTSUP;

    packet->proprietary = *header;
    packet->hasProprietary = 1;
    packet->blocks--;

    return 0;
}

/* The first block fixes the rate, and with it the room the packet needs. */
static int setRate(struct dmrDataPacket *packet, const enum dmrDataRate rate)
{
    bool confirmed = dmrDataHeader_confirmedBlocks(&packet->header);
    size_t size;

    if ((size_t)rate >= ARRAY_SIZE(blockLength))
        return -EINVAL;

    if (packet->hasRate)
        return (packet->rate == rate) ? 0 : -EINVAL;

    size = dmrData_blockData(rate, confirmed);
    if ((size * packet->blocks) > DMR_DATA_MAX_OCTETS)
        return -EINVAL;

    packet->rate = rate;
    packet->blockSize = size;
    packet->hasRate = 1;

    return 0;
}

static void storeBlock(struct dmrDataPacket *packet, const size_t n,
                       const uint8_t *data)
{
    memcpy(&packet->data[n * packet->blockSize], data, packet->blockSize);
    packet->received[n / BYTE_BITS] |= 1 << (n % BYTE_BITS);
    packet->count++;
}

static int addConfirmed(struct dmrDataPacket *packet, const uint8_t *octets)
{
    const uint8_t *data = &octets[CONFIRMED_OVERHEAD];
    uint8_t dbsn = (octets[0] >> DBSN_SHIFT) & DBSN_MASK;
    uint16_t sent = ((uint16_t)(octets[0] & CRC9_MSB) << BYTE_BITS) | octets[1];

    if (crc9(data, packet->blockSize, dbsn, packet->rate) != sent)
        return -EBADMSG;

    if (dbsn >= packet->blocks)
        return -ERANGE;

    if (blockReceived(packet, dbsn))
        return -EALREADY;

    storeBlock(packet, dbsn, data);

    return 0;
}

int dmrDataPacket_addBlock(struct dmrDataPacket *packet,
                           const enum dmrDataRate rate, const uint8_t *octets)
{
    int ret;

    if (packet->active == 0)
        return -EPROTO;

    ret = setRate(packet, rate);
    if (ret < 0)
        return ret;

    if (dmrDataHeader_confirmedBlocks(&packet->header)) {
        ret = addConfirmed(packet, octets);
        if (ret != -EBADMSG)
            packet->arrivals++;

        return ret;
    }

    if (packet->arrivals >= packet->blocks)
        return -ERANGE;

    storeBlock(packet, packet->arrivals, octets);
    packet->arrivals++;

    return 0;
}

int dmrDataPacket_skipBlock(struct dmrDataPacket *packet)
{
    if (packet->active == 0)
        return -EPROTO;

    if (packet->arrivals >= packet->blocks)
        return -ERANGE;

    packet->arrivals++;

    return 0;
}

bool dmrDataPacket_complete(const struct dmrDataPacket *packet)
{
    return (packet->active != 0) && (packet->count == packet->blocks);
}

/* Octets of pad between the user data and the message CRC. */
static size_t padOctets(const struct dmrDataHeader *header)
{
    if (isShortData(header))
        return header->bitPadding / BYTE_BITS;

    return header->padOctets;
}

int dmrDataPacket_finish(const struct dmrDataPacket *packet,
                         const uint8_t **payload, size_t *length)
{
    size_t total = (size_t)packet->blocks * packet->blockSize;
    size_t body = total - DMR_MESSAGE_CRC_LENGTH;
    size_t pad = padOctets(&packet->header);
    uint8_t crc[DMR_MESSAGE_CRC_LENGTH];

    if (packet->active == 0)
        return -EPROTO;

    if (!dmrDataPacket_complete(packet))
        return -EAGAIN;

    dmrData_messageCrc(packet->data, body, crc);
    if (memcmp(crc, &packet->data[body], sizeof(crc)) != 0)
        return -EBADMSG;

    if (pad > body)
        return -EMSGSIZE;

    *payload = packet->data;
    *length = body - pad;

    return 0;
}

static void fillFlags(const struct dmrDataPacket *packet, uint8_t *flags)
{
    memset(flags, FLAG_ALL_SET, DMR_RETRY_FLAGS_LENGTH);
    for (size_t n = 0; n < packet->blocks; n++) {
        if (!blockReceived(packet, n))
            flags[n / BYTE_BITS] &= ~(1 << (n % BYTE_BITS));
    }
}

int dmrDataPacket_buildResponse(const struct dmrDataPacket *packet,
                                const uint32_t ownId,
                                struct dmrDataHeader *header, uint8_t *flags)
{
    const struct dmrDataHeader *rx = &packet->header;
    const uint8_t *payload;
    size_t length;

    if ((packet->active == 0) || !dmrDataHeader_confirmedBlocks(rx))
        return -EPROTO;

    const bool complete = dmrDataPacket_complete(packet);

    // Only a selective response lists the blocks, in one flags block
    if ((complete == false) && (packet->blocks > RETRY_FLAGS))
        return -E2BIG;

    memset(header, 0, sizeof(*header));
    header->format = DMR_DPF_RESPONSE;
    header->sap = rx->sap;
    header->dstId = rx->srcId;
    header->srcId = ownId;
    header->respStatus = isShortData(rx) ? SHORT_DATA_STATUS : rx->sendSeq;

    if (complete == false) {
        header->respClass = DMR_RESPONSE_SACK;
        fillFlags(packet, flags);
        return 1;
    }

    if (dmrDataPacket_finish(packet, &payload, &length) == 0) {
        header->respClass = DMR_RESPONSE_ACK;
        header->respType = DMR_ACK_TYPE;
    } else {
        header->respClass = DMR_RESPONSE_NACK;
        header->respType = DMR_NACK_PACKET_CRC;
    }

    return 0;
}

/* Put the block count and the pad where the header's format keeps them. */
static int setCounts(struct dmrDataHeader *header, const size_t blocks,
                     const size_t pad)
{
    if (isShortData(header)) {
        if ((blocks > MAX_APPENDED) || ((pad * BYTE_BITS) > MAX_BIT_PADDING))
            return -EMSGSIZE;

        header->blocks = blocks;
        header->bitPadding = pad * BYTE_BITS;
        return 0;
    }

    if ((blocks > DMR_DATA_MAX_BLOCKS) || (pad > MAX_POC))
        return -EMSGSIZE;

    header->blocks = blocks;
    header->padOctets = pad;

    return 0;
}

static void writeConfirmed(uint8_t *block, const uint8_t dbsn,
                           const size_t size, const enum dmrDataRate rate)
{
    uint16_t crc = crc9(&block[CONFIRMED_OVERHEAD], size, dbsn, rate);

    block[0] = (dbsn << DBSN_SHIFT) | (crc >> BYTE_BITS);
    block[1] = crc & 0xFF;
}

/* Copy a block's share of the user data, padding with zeros past its end. */
static void fillBlock(uint8_t *data, const size_t start, const size_t size,
                      const uint8_t *payload, const size_t length)
{
    size_t copy = 0;

    if (start < length) {
        copy = ((length - start) < size) ? (length - start) : size;
        memcpy(data, &payload[start], copy);
    }

    memset(&data[copy], 0, size - copy);
}

int dmrData_buildBlocks(struct dmrDataHeader *header,
                        const enum dmrDataRate rate, const uint8_t *payload,
                        const size_t length, uint8_t *blocks, const size_t size)
{
    bool confirmed = dmrDataHeader_confirmedBlocks(header);
    size_t perBlock = dmrData_blockData(rate, confirmed);
    size_t offset = confirmed ? CONFIRMED_OVERHEAD : 0;
    size_t needed = length + DMR_MESSAGE_CRC_LENGTH;
    size_t count = (needed + perBlock - 1) / perBlock;
    size_t pad = (count * perBlock) - needed;
    uint32_t reg = 0;

    if (((count * perBlock) > DMR_DATA_MAX_OCTETS)
        || ((count * blockLength[rate]) > size)
        || (setCounts(header, count, pad) < 0))
        return -EMSGSIZE;

    /*
     * Every block carries an even number of octets, so no pair of the
     * message CRC straddles two blocks and it can run block by block.
     */
    for (size_t n = 0; n < count; n++) {
        uint8_t *data = &blocks[(n * blockLength[rate]) + offset];
        bool last = (n + 1) == count;
        size_t used = last ? perBlock - DMR_MESSAGE_CRC_LENGTH : perBlock;

        fillBlock(data, n * perBlock, used, payload, length);
        reg = crc32Update(reg, data, used);
        if (last)
            crc32Write(reg, &data[used]);
    }

    for (size_t n = 0; confirmed && (n < count); n++)
        writeConfirmed(&blocks[n * blockLength[rate]], n, perBlock, rate);

    return count;
}
