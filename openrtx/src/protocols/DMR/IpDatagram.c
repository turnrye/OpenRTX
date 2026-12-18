/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/IpDatagram.h"
#include <errno.h>
#include <string.h>

#define ID_MASK 0xFFFFFF
#define NET_SHIFT 24

/* IPv4 header fields, RFC 791. */
#define IP_VERSION_IHL 0x45
#define IP_VERSION_SHIFT 4
#define IP_VERSION 4
#define IP_IHL_MASK 0x0F
#define IP_WORD 4
#define IP_TOTAL_LENGTH 2
#define IP_IDENT 4
#define IP_FRAGMENT 6
#define IP_FRAGMENT_MASK 0x3FFF // More fragments and offset; DF is fine
#define IP_TTL 8
#define IP_PROTOCOL 9
#define IP_CHECKSUM 10
#define IP_SRC 12
#define IP_DST 16
#define IP_PROTO_UDP 17

/*
 * Time to live of the full header: the value header decompression rebuilds,
 * ETSI TS 102 361-3 clause 7.2.2.8 (page 42).
 */
#define IP_TTL_DEFAULT 64

/* UDP header fields, RFC 768. */
#define UDP_SRC 0
#define UDP_DST 2
#define UDP_LENGTH 4
#define UDP_CHECKSUM 6

/*
 * Compressed header, ETSI TS 102 361-3 table 7.14 (page 43): the IPv4
 * identification, SAID and DAID, then two octets that each hold one opcode
 * bit and a 7-bit port identifier, then up to two extended headers.
 */
#define HC_LENGTH 5
#define HC_SAID_SHIFT 4
#define HC_ID_MASK 0x0F
#define HC_OPCODE_BIT 0x80
#define HC_PORT_MASK 0x7F
#define HC_EXT_LENGTH 2

/* Port identifiers, tables 7.17 and 7.18 (page 44). */
enum portId {
    PID_EXTENDED = 0,
    PID_TEXT = 1,
    PID_LIP = 2,
};

/* Address identifiers, tables 7.15 and 7.16 (pages 43 and 44). */
enum addressId {
    AID_RADIO = 0,
    AID_USB = 1,
    AID_GROUP = 2,
};

static uint16_t get16(const uint8_t *octets)
{
    return ((uint16_t)octets[0] << 8) | octets[1];
}

static uint32_t get32(const uint8_t *octets)
{
    return ((uint32_t)get16(octets) << 16) | get16(&octets[2]);
}

static void put16(uint8_t *octets, const uint16_t value)
{
    octets[0] = value >> 8;
    octets[1] = value & 0xFF;
}

static void put32(uint8_t *octets, const uint32_t value)
{
    put16(octets, value >> 16);
    put16(&octets[2], value & 0xFFFF);
}

uint32_t dmrIp_address(const uint32_t id, const bool group)
{
    uint32_t net = group ? DMR_IP_NET_GROUP : DMR_IP_NET_UNIT;

    return (net << NET_SHIFT) | (id & ID_MASK);
}

int dmrUdp_parse(const uint8_t *data, const size_t length,
                 struct dmrUdpDatagram *datagram)
{
    size_t ihl;
    size_t total;
    size_t udpLength;
    const uint8_t *udp;

    if (length < DMR_IPV4_HEADER_LENGTH)
        return -EMSGSIZE;

    ihl = (data[0] & IP_IHL_MASK) * IP_WORD;
    total = get16(&data[IP_TOTAL_LENGTH]);
    if (((data[0] >> IP_VERSION_SHIFT) != IP_VERSION)
        || (ihl < DMR_IPV4_HEADER_LENGTH) || (data[IP_PROTOCOL] != IP_PROTO_UDP)
        || ((get16(&data[IP_FRAGMENT]) & IP_FRAGMENT_MASK) != 0))
        return -EPROTO;

    if ((total > length) || ((ihl + DMR_UDP_HEADER_LENGTH) > total))
        return -EMSGSIZE;

    udp = &data[ihl];
    udpLength = get16(&udp[UDP_LENGTH]);
    if ((udpLength < DMR_UDP_HEADER_LENGTH) || ((ihl + udpLength) > total))
        return -EMSGSIZE;

    datagram->srcIp = get32(&data[IP_SRC]);
    datagram->dstIp = get32(&data[IP_DST]);
    datagram->ident = get16(&data[IP_IDENT]);
    datagram->srcPort = get16(&udp[UDP_SRC]);
    datagram->dstPort = get16(&udp[UDP_DST]);
    datagram->payload = &udp[DMR_UDP_HEADER_LENGTH];
    datagram->length = udpLength - DMR_UDP_HEADER_LENGTH;

    return 0;
}

/* The well-known port of a port identifier, 0 for none. */
static uint16_t knownPort(const uint8_t pid)
{
    switch (pid) {
        case PID_TEXT:
            return DMR_PORT_TEXT;

        case PID_LIP:
            return DMR_PORT_LIP;

        default:
            return 0;
    }
}

static int networkOf(const uint8_t aid, uint32_t *net)
{
    switch (aid) {
        case AID_RADIO:
            *net = DMR_IP_NET_UNIT;
            return 0;

        case AID_USB:
            *net = DMR_IP_NET_UNIT + 1;
            return 0;

        case AID_GROUP:
            *net = DMR_IP_NET_GROUP;
            return 0;

        default:
            return -EPROTO;
    }
}

/*
 * Resolve a port identifier: a known port, or the next extended header.
 * Manufacturer identifiers have no port this side can know.
 */
static int resolvePort(const uint8_t pid, const uint8_t *data,
                       const size_t length, size_t *used, uint16_t *port)
{
    if (pid != PID_EXTENDED) {
        *port = knownPort(pid);
        return (*port != 0) ? 0 : -EPROTO;
    }

    if ((*used + HC_EXT_LENGTH) > length)
        return -EMSGSIZE;

    *port = get16(&data[*used]);
    *used += HC_EXT_LENGTH;

    return 0;
}

int dmrUdp_parseCompressed(const struct dmrDataHeader *header,
                           const uint8_t *data, const size_t length,
                           struct dmrUdpDatagram *datagram)
{
    struct dmrUdpDatagram dg;
    size_t used = HC_LENGTH;
    uint32_t srcNet;
    uint32_t dstNet;
    int ret;

    if (length < HC_LENGTH)
        return -EMSGSIZE;

    /* Opcode 00 is UDP/IPv4, table 7.19; others are reserved. */
    if (((data[3] | data[4]) & HC_OPCODE_BIT) != 0)
        return -EPROTO;

    ret = networkOf(data[2] >> HC_SAID_SHIFT, &srcNet);
    if (ret == 0)
        ret = networkOf(data[2] & HC_ID_MASK, &dstNet);
    if (ret == 0)
        ret = resolvePort(data[3] & HC_PORT_MASK, data, length, &used,
                          &dg.srcPort);
    if (ret == 0)
        ret = resolvePort(data[4] & HC_PORT_MASK, data, length, &used,
                          &dg.dstPort);
    if (ret < 0)
        return ret;

    dg.ident = get16(data);
    dg.srcIp = (srcNet << NET_SHIFT) | (header->srcId & ID_MASK);
    dg.dstIp = (dstNet << NET_SHIFT) | (header->dstId & ID_MASK);
    dg.payload = &data[used];
    dg.length = length - used;
    *datagram = dg;

    return 0;
}

/* One's complement sum of 16-bit words, RFC 1071, not yet folded. */
static uint32_t sum16(uint32_t sum, const uint8_t *data, const size_t length)
{
    for (size_t i = 0; i < length; i += 2) {
        uint16_t low = ((i + 1) < length) ? data[i + 1] : 0;
        sum += ((uint16_t)data[i] << 8) | low;
    }

    return sum;
}

static uint16_t fold(uint32_t sum)
{
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);

    return ~sum & 0xFFFF;
}

static uint16_t udpChecksum(const uint8_t *ip, const uint8_t *udp,
                            const size_t udpLength)
{
    uint32_t sum = sum16(0, &ip[IP_SRC], 8); // Source and destination
    uint16_t checksum;

    sum += IP_PROTO_UDP + udpLength;
    checksum = fold(sum16(sum, udp, udpLength));

    /* A computed zero is sent as all ones, RFC 768. */
    return (checksum == 0) ? 0xFFFF : checksum;
}

int dmrUdp_build(const struct dmrUdpDatagram *datagram, uint8_t *out,
                 const size_t size)
{
    size_t udpLength = DMR_UDP_HEADER_LENGTH + datagram->length;
    size_t total = DMR_IPV4_HEADER_LENGTH + udpLength;
    uint8_t *udp = &out[DMR_IPV4_HEADER_LENGTH];

    if ((total > size) || (total > UINT16_MAX))
        return -EMSGSIZE;

    memset(out, 0, DMR_IPV4_HEADER_LENGTH + DMR_UDP_HEADER_LENGTH);
    out[0] = IP_VERSION_IHL;
    put16(&out[IP_TOTAL_LENGTH], total);
    put16(&out[IP_IDENT], datagram->ident);
    out[IP_TTL] = IP_TTL_DEFAULT;
    out[IP_PROTOCOL] = IP_PROTO_UDP;
    put32(&out[IP_SRC], datagram->srcIp);
    put32(&out[IP_DST], datagram->dstIp);
    put16(&out[IP_CHECKSUM], fold(sum16(0, out, DMR_IPV4_HEADER_LENGTH)));

    put16(&udp[UDP_SRC], datagram->srcPort);
    put16(&udp[UDP_DST], datagram->dstPort);
    put16(&udp[UDP_LENGTH], udpLength);
    memcpy(&udp[DMR_UDP_HEADER_LENGTH], datagram->payload, datagram->length);
    put16(&udp[UDP_CHECKSUM], udpChecksum(out, udp, udpLength));

    return total;
}
