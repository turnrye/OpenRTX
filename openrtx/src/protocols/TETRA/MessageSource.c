/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core/messages.h"
#include "protocols/TETRA/MessageSource.h"
#include "protocols/TETRA/tetra.h"
#include "rtx/rtx.h"

#ifdef CONFIG_TETRA

/* A status has no text of its own: it is shown as its number */
#define STATUS_TEXT_SIZE 16

static void copyAddr(char *dst, const char *src)
{
    strncpy(dst, src, MSG_ADDR_MAX_LEN - 1);
    dst[MSG_ADDR_MAX_LEN - 1] = '\0';
}

static int processRx(const struct pktDesc *pkt)
{
    if (pkt->res <= (ssize_t)TETRA_PKT_HEADER)
        return -EINVAL;

    const struct tetraPacket *packet = (const struct tetraPacket *)pkt->buffer;
    char status[STATUS_TEXT_SIZE];
    struct message msg = { 0 };

    if (packet->kind == TETRA_SDS_KIND_STATUS) {
        snprintf(status, sizeof(status), "Status %u", packet->status);
        msg.body = status;
    } else {
        msg.body = packet->text;
    }

    msg.bodyLen = (uint16_t)strlen(msg.body);
    if (msg.bodyLen == 0)
        return -EPROTO;

    msg.mode = OPMODE_TETRA;
    msg.direction = MSG_DIR_RX;
    msg.status = MSG_STATUS_RECEIVED;
    msg.unread = 1;
    copyAddr(msg.sender, packet->src);
    copyAddr(msg.recipient, packet->dst);

    int32_t seq = messages_store(&msg);
    return (seq < 0) ? seq : 0;
}

static int formatTx(const struct message *msg, struct pktDesc *pkt)
{
    if (pkt->size < sizeof(struct tetraPacket))
        return -EINVAL;

    if ((msg->bodyLen == 0) || (msg->bodyLen >= TETRA_TEXT_SIZE))
        return -EMSGSIZE;

    /* The recipient is an identity in decimal: anything else is everybody */
    char *end;
    unsigned long dst = strtoul(msg->recipient, &end, 10);
    if ((end == msg->recipient) || (*end != '\0')
        || (dst > TETRA_BROADCAST_SSI))
        dst = TETRA_BROADCAST_SSI;

    struct tetraPacket *packet = (struct tetraPacket *)pkt->buffer;
    memset(packet, 0, TETRA_PKT_HEADER);
    snprintf(packet->dst, sizeof(packet->dst), "%lu", dst);
    packet->kind = TETRA_SDS_KIND_TEXT;
    memcpy(packet->text, msg->body, msg->bodyLen);
    packet->text[msg->bodyLen] = '\0';
    pkt->size = TETRA_PKT_HEADER + msg->bodyLen + 1;

    return 0;
}

const struct messageSrc tetra_sds_src = {
    .processRx = processRx,
    .formatTx = formatTx,
    .broadcastAddr = TETRA_BROADCAST_ADDR,
    .name = "TETRA SDS",
    .mode = OPMODE_TETRA,
};

#endif /* CONFIG_TETRA */
