/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_IPDATAGRAM_H
#define DMR_IPDATAGRAM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "protocols/DMR/DataHeader.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * UDP ports of the data applications. The ETSI ones are defaults from ETSI TS
 * 102 361-3 clause 5.7 (page 35); the Motorola ones are de facto, from
 * open-source decoders and the KY4YI specification.
 */
enum dmrUdpPort {
    DMR_PORT_LRRP = 4001, ///< Motorola location, LRRP.
    DMR_PORT_ARS = 4005,  ///< Motorola registration, ARS.
    DMR_PORT_TMS = 4007,  ///< Motorola text messages, TMS.
    DMR_PORT_TEXT = 5016, ///< ETSI text messages, UTF-16BE.
    DMR_PORT_LIP = 5017,  ///< ETSI location, LIP.
};

/**
 * First octet of the IPv4 address of a unit and of a group, ETSI TS 102 361-3
 * clause 5.1.1 (page 15): the low 24 bits are the DMR ID. The standard leaves
 * the network configurable; 12 and 225 are what Motorola radios and the
 * KY4YI specification use.
 */
#define DMR_IP_NET_UNIT 12
#define DMR_IP_NET_GROUP 225

/** Octets of the IPv4 header with no options and of the UDP header. */
#define DMR_IPV4_HEADER_LENGTH 20
#define DMR_UDP_HEADER_LENGTH 8

/**
 * A UDP datagram, as carried over DMR packet data.
 */
struct dmrUdpDatagram {
    const uint8_t *payload; ///< UDP payload, inside the received data.
    size_t length;          ///< Octets of UDP payload.
    uint32_t srcIp;         ///< Source IPv4 address.
    uint32_t dstIp;         ///< Destination IPv4 address.
    uint16_t srcPort;       ///< Source UDP port.
    uint16_t dstPort;       ///< Destination UDP port.
    uint16_t ident;         ///< IPv4 identification.
};

/**
 * Get the IPv4 address of a unit or a group.
 *
 * @param id: DMR ID.
 * @param group: true for a talkgroup.
 * @return the address, as a 32-bit number.
 */
uint32_t dmrIp_address(const uint32_t id, const bool group);

/**
 * Read a UDP datagram in a full IPv4 header, SAP 4.
 *
 * The IP and UDP checksums are not checked: the message CRC already guards
 * the data on the air, and a sender that gets a checksum wrong would lose
 * every message.
 *
 * @param data: the packet's user data.
 * @param length: octets of user data.
 * @param datagram: destination; its payload points into data.
 * @return 0 on success, -EPROTO for an IP packet that is not version 4 UDP
 * or is fragmented, -EMSGSIZE when the lengths in the headers exceed the
 * data.
 */
int dmrUdp_parse(const uint8_t *data, const size_t length,
                 struct dmrUdpDatagram *datagram);

/**
 * Read a UDP datagram behind a compressed header, SAP 3, ETSI TS 102 361-3
 * clause 7.2.3, table 7.14 (page 43). The addresses come from the data header
 * and the address identifiers: radio network DMR_IP_NET_UNIT, USB network one
 * above it, group network DMR_IP_NET_GROUP.
 *
 * @param header: the data header of the packet.
 * @param data: the packet's user data.
 * @param length: octets of user data.
 * @param datagram: destination; its payload points into data.
 * @return 0 on success, -EPROTO for a reserved opcode or port identifier,
 * -EMSGSIZE when the data is shorter than the compressed header.
 */
int dmrUdp_parseCompressed(const struct dmrDataHeader *header,
                           const uint8_t *data, const size_t length,
                           struct dmrUdpDatagram *datagram);

/**
 * Build a datagram with full IPv4 and UDP headers, checksums included.
 *
 * @param datagram: addresses, ports, identification and payload.
 * @param out: destination.
 * @param size: size of the destination.
 * @return octets written on success, -EMSGSIZE if they would not fit.
 */
int dmrUdp_build(const struct dmrUdpDatagram *datagram, uint8_t *out,
                 const size_t size);

#ifdef __cplusplus
}
#endif

#endif /* DMR_IPDATAGRAM_H */
