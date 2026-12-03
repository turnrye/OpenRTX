/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/MessageSource.h"
#include "protocols/DMR/DataControl.h"
#include "rtx/rtx.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Prefix of a group address. */
#define GROUP_MARK '#'

/* Highest DMR ID, 24 bits. */
#define DMR_ID_MAX 0xFFFFFF

/*
 * The talkgroup containing every radio, FFFFFF, ETSI TS 102 361-1 annex A,
 * table A.1.
 */
#define ALL_CALL "#16777215"

/* A DMR ID in decimal, 8 digits at most, a group's with the group mark. */
static void formatAddress(char *out, const uint32_t id, const bool group)
{
    sniprintf(out, MSG_ADDR_MAX_LEN, "%s%lu", group ? "#" : "",
              (unsigned long)(id & DMR_ID_MAX));
}

/**
 * Read an address.
 *
 * @param address: the address.
 * @param id: set to the DMR ID.
 * @param group: set to whether it is a group.
 * @return 0 on success, -EINVAL for something that is not a DMR ID.
 */
static int parseAddress(const char *address, uint32_t *id, bool *group)
{
    char *end;

    *group = (address[0] == GROUP_MARK);
    if (*group)
        address++;

    if ((address[0] < '0') || (address[0] > '9'))
        return -EINVAL;

    unsigned long value = strtoul(address, &end, 10);
    if ((*end != '\0') || (value == 0) || (value > DMR_ID_MAX))
        return -EINVAL;

    *id = value;
    return 0;
}

static int processRx(const struct pktDesc *pkt)
{
    if ((pkt->buffer == NULL) || (pkt->res <= (ssize_t)DMR_TEXT_PKT_HEADER))
        return -EINVAL;

    const struct dmrTextPacket *packet = pkt->buffer;
    size_t room = pkt->res - DMR_TEXT_PKT_HEADER;
    size_t length = strnlen(packet->text, room);
    if (length == room)
        return -EPROTO;

    struct message msg;
    memset(&msg, 0, sizeof(msg));
    msg.body = packet->text;
    msg.bodyLen = length;
    msg.type = packet->format;
    msg.mode = OPMODE_DMR;
    msg.direction = MSG_DIR_RX;
    msg.status = MSG_STATUS_RECEIVED;
    msg.unread = 1;
    formatAddress(msg.sender, packet->srcId, false);
    formatAddress(msg.recipient, packet->dstId, packet->group);

    int32_t seq = messages_store(&msg);
    return (seq < 0) ? seq : 0;
}

static int formatTx(const struct message *msg, struct pktDesc *pkt)
{
    uint32_t dstId;
    bool group;

    if ((pkt->buffer == NULL) || (pkt->size <= DMR_TEXT_PKT_HEADER)
        || (msg->bodyLen == 0))
        return -EINVAL;

    if (msg->type > DMR_TEXT_DEFINED)
        return -ENOTSUP;

    if (parseAddress(msg->recipient, &dstId, &group) < 0)
        return -EINVAL;

    size_t room = pkt->size - DMR_TEXT_PKT_HEADER;
    if (room > DMR_TEXT_MAX_OCTETS)
        room = DMR_TEXT_MAX_OCTETS;
    if (msg->bodyLen >= room)
        return -EMSGSIZE;

    struct dmrTextPacket *packet = pkt->buffer;
    memset(packet, 0, DMR_TEXT_PKT_HEADER);
    packet->dstId = dstId;
    packet->format = msg->type;
    packet->group = group;
    packet->confirmed = (group == false);
    packet->rate = group ? DMR_RATE_1_2 : DMR_RATE_3_4;
    memcpy(packet->text, msg->body, msg->bodyLen);
    packet->text[msg->bodyLen] = '\0';
    pkt->size = DMR_TEXT_PKT_HEADER + msg->bodyLen + 1;

    return 0;
}

const struct messageSrc dmr_text_src = {
    .processRx = processRx,
    .formatTx = formatTx,
    .broadcastAddr = ALL_CALL,
    .name = "DMR text",
    .mode = OPMODE_DMR,
};
