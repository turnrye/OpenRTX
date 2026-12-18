/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_MNIS_H
#define DMR_MNIS_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "protocols/DMR/DataPacket.h"
#include "protocols/DMR/IpDatagram.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Motorola sends the UDP datagrams of its data applications without their
 * IPv4 and UDP headers: a packet of SAP 9, proprietary, whose proprietary
 * header (MFID 0x10, its own SAP 1) stands for them. The open-source
 * decoders call it the MNIS header, after the Motorola Network Interface
 * Service gateway. Motorola publishes nothing on it; the layout below comes
 * from DSD-FME (dmr_block.c) and SDRTrunk (MNISProprietaryDataHeader), and
 * the message CRC from off-air packets.
 *
 * The eight octets of manufacturer data are:
 *
 * - octet 0: 0x02 on every one seen, where the Motorola encryption header
 *   has its algorithm;
 * - octet 1: a message type, 0x01 from a radio and 0x04 from the gateway on
 *   the packets seen;
 * - octet 2: the application, an enum dmrMnisApp;
 * - octets 3 and 4: a 16-bit packet number, which goes up by one with each
 *   new packet from a radio, as the IPv4 identification does;
 * - octets 5 to 7: the first three octets of the UDP payload.
 *
 * The data blocks carry the rest of the UDP payload.
 */

/** Manufacturer ID of the MNIS header, Motorola. */
#define DMR_MNIS_MFID 0x10

/** SAP the MNIS header gives, 1, reserved in the standard. */
#define DMR_MNIS_SAP 0x1

/** Manufacturer data octet 0 of an MNIS header. */
#define DMR_MNIS_FORMAT 0x02

/** UDP payload octets the MNIS header carries. */
#define DMR_MNIS_PREFIX_LENGTH 3

/**
 * Octets of the MNIS header that the message CRC covers ahead of the data:
 * manufacturer data octets 1 to 7.
 */
#define DMR_MNIS_LEAD_LENGTH 7

/**
 * Applications, MNIS header octet 2, as DSD-FME and SDRTrunk name them.
 */
enum dmrMnisApp {
    DMR_MNIS_LOCATION = 0x01, ///< Location, LRRP behind the gateway.
    DMR_MNIS_LRRP = 0x11,     ///< Location request/response, LRRP.
    DMR_MNIS_ARS = 0x33,      ///< Automatic registration service, ARS.
    DMR_MNIS_XCMP = 0x88,     ///< Extensible command message protocol.
};

/**
 * A UDP datagram that came behind an MNIS header.
 */
struct dmrMnisDatagram {
    struct dmrUdpDatagram udp; ///< Addresses, ports, packet number, payload.
    uint8_t app;               ///< An enum dmrMnisApp.
    uint8_t type;              ///< Message type, octet 1 of the header.
};

/**
 * Tell whether a proprietary header is an MNIS header.
 *
 * @param header: the proprietary header, as dmrDataHeader_parse() read it.
 * @return true for an MNIS header.
 */
bool dmrMnis_isHeader(const struct dmrDataHeader *header);

/**
 * Check a complete packet that came with an MNIS header and rebuild its UDP
 * datagram.
 *
 * The message CRC is that of dmrData_messageCrc() run over manufacturer data
 * octets 1 to 7 and then the user data and pad: an odd number of octets, so
 * the last pad octet stays out of the last 16-bit word and out of the CRC.
 * The packet number becomes the IPv4 identification; the addresses are the
 * DMR_IP_NET_UNIT or DMR_IP_NET_GROUP addresses of the data header, and both
 * ports are the application's, as Motorola uses one port per application on
 * both ends, or 0 when the application has none known.
 *
 * @param packet: packet whose blocks have all arrived.
 * @param buffer: room for the payload, at least DMR_MNIS_LEAD_LENGTH octets
 * more than the user data of the blocks; the datagram's payload points into
 * it.
 * @param size: size of the buffer.
 * @param datagram: destination.
 * @return 0 on success, -EPROTO if the packet has no MNIS header, -EAGAIN if
 * blocks are missing, -EMSGSIZE if the buffer is too small or the pad count
 * is larger than the data, -EBADMSG if the message CRC fails.
 */
int dmrMnis_finish(const struct dmrDataPacket *packet, uint8_t *buffer,
                   const size_t size, struct dmrMnisDatagram *datagram);

#ifdef __cplusplus
}
#endif

#endif /* DMR_MNIS_H */
