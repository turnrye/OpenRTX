/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Mnis.h"
#include <errno.h>
#include <string.h>

/* Manufacturer data octets of the MNIS header, see Mnis.h. */
#define MF_FORMAT 0
#define MF_TYPE 1
#define MF_APP 2
#define MF_NUMBER 3

/*
 * Octets of the lead ahead of the UDP payload in the buffer: the message
 * type, the application and the packet number.
 */
#define LEAD_HEADER (DMR_MNIS_LEAD_LENGTH - DMR_MNIS_PREFIX_LENGTH)

bool dmrMnis_isHeader(const struct dmrDataHeader *header)
{
    return (header->format == DMR_DPF_PROPRIETARY)
        && (header->mfid == DMR_MNIS_MFID) && (header->sap == DMR_MNIS_SAP)
        && (header->mfData[MF_FORMAT] == DMR_MNIS_FORMAT);
}

static uint16_t appPort(const uint8_t app)
{
    switch (app) {
        case DMR_MNIS_LOCATION:
        case DMR_MNIS_LRRP:
            return DMR_PORT_LRRP;

        case DMR_MNIS_ARS:
            return DMR_PORT_ARS;

        default:
            return 0;
    }
}

int dmrMnis_finish(const struct dmrDataPacket *packet, uint8_t *buffer,
                   const size_t size, struct dmrMnisDatagram *datagram)
{
    const struct dmrDataHeader *header = &packet->header;
    const uint8_t *mf = packet->proprietary.mfData;
    size_t body = (size_t)packet->blocks * packet->blockSize;
    size_t data = body - DMR_MESSAGE_CRC_LENGTH;
    size_t lead = DMR_MNIS_LEAD_LENGTH + data;
    uint8_t crc[DMR_MESSAGE_CRC_LENGTH];
    struct dmrUdpDatagram *udp = &datagram->udp;

    if ((packet->active == 0) || (packet->hasProprietary == 0)
        || !dmrMnis_isHeader(&packet->proprietary))
        return -EPROTO;

    if (!dmrDataPacket_complete(packet))
        return -EAGAIN;

    if ((size < lead) || (header->padOctets > data))
        return -EMSGSIZE;

    memcpy(buffer, &mf[MF_TYPE], DMR_MNIS_LEAD_LENGTH);
    memcpy(&buffer[DMR_MNIS_LEAD_LENGTH], packet->data, data);

    /* The lead is odd and the data even: the last octet is left out. */
    dmrData_messageCrc(buffer, lead - 1, crc);
    if (memcmp(crc, &packet->data[data], sizeof(crc)) != 0)
        return -EBADMSG;

    datagram->type = mf[MF_TYPE];
    datagram->app = mf[MF_APP];
    udp->ident = ((uint16_t)mf[MF_NUMBER] << 8) | mf[MF_NUMBER + 1];
    udp->srcIp = dmrIp_address(header->srcId, false);
    udp->dstIp = dmrIp_address(header->dstId, header->group != 0);
    udp->srcPort = appPort(datagram->app);
    udp->dstPort = udp->srcPort;
    udp->payload = &buffer[LEAD_HEADER];
    udp->length = DMR_MNIS_PREFIX_LENGTH + data - header->padOctets;

    return 0;
}
