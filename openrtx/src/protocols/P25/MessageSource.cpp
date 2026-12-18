/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include "core/messages.h"
#include "protocols/P25/SmsPacket.hpp"
#include "protocols/P25/MessageSource.h"
#include "protocols/P25/p25.h"
#include "rtx/rtx.h"

#ifdef CONFIG_P25

/*
 * A P25 packet buffer carries the source and destination radio IDs as
 * decimal strings in front of the packet payload. On reception pktDesc::res
 * holds the payload length.
 */
static_assert(sizeof(struct p25Packet) <= MSG_PKT_MAX_SIZE,
              "P25 packets must fit in an inbox packet buffer");
static_assert(sizeof(p25Packet::src) <= MSG_ADDR_MAX_LEN,
              "P25 addresses must fit in a message address");

/**
 * \internal
 * Parse a decimal radio ID ("16777215" at the widest).
 *
 * @return true with *id set on a complete, in-range decimal string.
 */
static bool parseId(const char *addr, uint32_t &id)
{
    if ((addr == nullptr) || (addr[0] == '\0'))
        return false;
    char *end = nullptr;
    unsigned long v = strtoul(addr, &end, 10);
    if ((end == addr) || (*end != '\0') || (v > 0x00FFFFFFUL))
        return false;
    id = static_cast<uint32_t>(v);
    return true;
}

static void copyAddr(char *dst, const char *src)
{
    strncpy(dst, src, MSG_ADDR_MAX_LEN - 1);
    dst[MSG_ADDR_MAX_LEN - 1] = '\0';
}

static int processRx(const struct pktDesc *pkt)
{
    if ((pkt->buffer == nullptr) || (pkt->res <= 0))
        return -EINVAL;

    auto *packet = static_cast<const struct p25Packet *>(pkt->buffer);
    char text[MSG_BODY_MAX_LEN];
    size_t textLen = P25::smsPacket_getText(packet->payload, pkt->res, text,
                                            sizeof(text));
    if (textLen == 0)
        return -EPROTO;

    struct message msg = {};
    msg.body = text;
    msg.bodyLen = textLen;
    msg.mode = OPMODE_P25;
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
    if ((pkt->buffer == nullptr) || (pkt->size <= P25_PKT_HEADER))
        return -EINVAL;

    if (msg->bodyLen == 0)
        return -EINVAL;

    // Sender: the compose form's sender field if it is a radio ID, our own
    // configured ID otherwise.
    uint32_t srcId;
    if (!parseId(msg->sender, srcId)) {
        srcId = rtx_getStatus()->p25SrcId;
        if (srcId == 0)
            return -EINVAL;
    }

    uint32_t dstId;
    if (!parseId(msg->recipient, dstId))
        dstId = P25_BROADCAST_LLID;

    auto *packet = static_cast<struct p25Packet *>(pkt->buffer);
    size_t capacity = std::min<size_t>(pkt->size - P25_PKT_HEADER,
                                       P25_MAX_PACKET_DATA);

    size_t len = P25::smsPacket_format(msg->body, msg->bodyLen, packet->payload,
                                       capacity, srcId, dstId);
    if (len == 0)
        return -EMSGSIZE;

    snprintf(packet->src, sizeof(packet->src), "%lu",
             static_cast<unsigned long>(srcId));
    snprintf(packet->dst, sizeof(packet->dst), "%lu",
             static_cast<unsigned long>(dstId));
    pkt->size = P25_PKT_HEADER + len;

    return 0;
}

#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
const struct messageSrc p25_sms_src = {
    .processRx = processRx,
    .formatTx = formatTx,
    .broadcastAddr = P25_BROADCAST_ADDR,
    .name = "P25 SMS",
    .mode = OPMODE_P25,
};
#pragma GCC diagnostic pop

#endif /* CONFIG_P25 */
