/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <errno.h>
#include <string>
#include "core/messages.h"
#include "protocols/P25/p25.h"
#include "protocols/P25/SmsPacket.hpp"
#include "protocols/P25/MessageSource.h"
#include "rtx_packet_stub.h"

static constexpr size_t HEADER = offsetof(struct p25Packet, payload);

/* Reset the inbox and activate it for P25, as the UI thread would. */
static void setup()
{
    rtxStub_reset();
    rtxStub_setOwnId(123456);
    messages_init();
    REQUIRE(messages_registerSource(&p25_sms_src) == 0);
    messages_task(OPMODE_P25);
}

/* Build a received packet descriptor carrying an SMS from src to dst. */
static struct pktDesc rxPacket(struct p25Packet &packet, const char *src,
                               const char *dst, const std::string &text)
{
    memset(&packet, 0, sizeof(packet));
    strncpy(packet.src, src, sizeof(packet.src));
    strncpy(packet.dst, dst, sizeof(packet.dst));
    size_t len = P25::smsPacket_format(text.data(), text.size(),
                                       packet.payload,
                                       sizeof(packet.payload),
                                       strtoul(src, nullptr, 10),
                                       strtoul(dst, nullptr, 10));
    REQUIRE(len > 0);

    struct pktDesc desc = {};
    desc.status = PKT_STATUS_DONE;
    desc.buffer = &packet;
    desc.size = sizeof(packet);
    desc.res = (ssize_t)len;

    return desc;
}

static struct message txMessage(const char *body)
{
    struct message msg = {};

    msg.body = body;
    msg.bodyLen = strlen(body);
    msg.mode = OPMODE_P25;
    strcpy(msg.sender, "123456");
    strcpy(msg.recipient, "654321");

    return msg;
}

TEST_CASE("p25_sms: source serves the P25 opmode", "[p25][messages]")
{
    CHECK(p25_sms_src.mode == OPMODE_P25);
    CHECK(std::string(p25_sms_src.name) == "P25 SMS");
    CHECK(p25_sms_src.processRx != nullptr);
    CHECK(p25_sms_src.formatTx != nullptr);
    CHECK(std::string(p25_sms_src.broadcastAddr) == "16777215");
}

TEST_CASE("p25_sms: a received SMS is filed in the inbox", "[p25][messages]")
{
    setup();

    struct p25Packet packet;
    struct pktDesc desc = rxPacket(packet, "654321", "123456", "Hello");

    REQUIRE(p25_sms_src.processRx(&desc) == 0);
    REQUIRE(messages_count() == 1);

    const struct message *msg = messages_get(0);
    CHECK(std::string(msg->body) == "Hello");
    CHECK(msg->bodyLen == 5);
    CHECK(std::string(msg->sender) == "654321");
    CHECK(std::string(msg->recipient) == "123456");
    CHECK(msg->mode == OPMODE_P25);
    CHECK(msg->direction == MSG_DIR_RX);
    CHECK(msg->status == MSG_STATUS_RECEIVED);
    CHECK(msg->unread == 1);
}

TEST_CASE("p25_sms: packets that are not text are ignored",
          "[p25][messages]")
{
    setup();

    struct p25Packet packet;
    struct pktDesc desc = rxPacket(packet, "654321", "123456", "Hello");

    packet.payload[2] = 0xAA; // IPv4 version nibble (after SNDCP) broken
    CHECK(p25_sms_src.processRx(&desc) == -EPROTO);

    desc.res = 0;
    CHECK(p25_sms_src.processRx(&desc) == -EINVAL);

    desc.res = -EIO;
    CHECK(p25_sms_src.processRx(&desc) == -EINVAL);

    CHECK(messages_count() == 0);
}

TEST_CASE("p25_sms: an outgoing SMS is framed for the air",
          "[p25][messages]")
{
    setup();

    struct p25Packet packet;
    memset(&packet, 0xAA, sizeof(packet));
    struct pktDesc desc = {};
    desc.buffer = &packet;
    desc.size = sizeof(packet);

    struct message msg = txMessage("Hello");
    REQUIRE(p25_sms_src.formatTx(&msg, &desc) == 0);

    CHECK(desc.size == HEADER + 2 + 20 + 8 + 6 + 10);
    CHECK(std::string(packet.src) == "123456");
    CHECK(std::string(packet.dst) == "654321");
    CHECK(packet.payload[0] == 0x00); // SNDCP
    CHECK(packet.payload[2] == 0x45); // IPv4

    // Empty sender falls back to the configured own ID.
    msg = txMessage("Hello");
    msg.sender[0] = '\0';
    REQUIRE(p25_sms_src.formatTx(&msg, &desc) == 0);
    CHECK(std::string(packet.src) == "123456");

    // A non-numeric recipient sends to the broadcast ID.
    msg = txMessage("Hello");
    strcpy(msg.recipient, "all");
    REQUIRE(p25_sms_src.formatTx(&msg, &desc) == 0);
    CHECK(std::string(packet.dst) == "16777215");
}

TEST_CASE("p25_sms: format rejects what does not fit a packet",
          "[p25][messages]")
{
    setup();

    struct p25Packet packet;
    struct pktDesc desc = {};
    desc.buffer = &packet;
    desc.size = sizeof(packet);

    struct message msg = txMessage("");
    CHECK(p25_sms_src.formatTx(&msg, &desc) == -EINVAL);

    // UCS-2 doubles the text: a 400-octet body (800 UCS-2 octets plus the
    // 36-octet encapsulation) no longer fits the 825-octet payload and is
    // refused instead of truncated.
    std::string tooLong(400, 'z');
    msg = txMessage(tooLong.c_str());
    CHECK(p25_sms_src.formatTx(&msg, &desc) == -EMSGSIZE);

    msg = txMessage("Hello");
    desc.size = HEADER + 40;
    CHECK(p25_sms_src.formatTx(&msg, &desc) == -EMSGSIZE);

    desc.size = HEADER;
    CHECK(p25_sms_src.formatTx(&msg, &desc) == -EINVAL);
}

TEST_CASE("p25_sms: a sent SMS loops back through the inbox",
          "[p25][messages]")
{
    setup();

    /* Reception is armed by setup(); send. */
    struct pktDesc *rx = rtxStub_rxDesc();
    REQUIRE(rx != nullptr);

    struct message msg = txMessage("Round trip");
    REQUIRE(messages_send(&msg) == 0);
    REQUIRE(messages_count() == 1);
    CHECK(messages_get(0)->status == MSG_STATUS_SENDING);

    struct pktDesc *tx = rtxStub_txDesc();
    REQUIRE(tx != nullptr);

    /* Deliver the transmitted packet as if it had been received. */
    memcpy(rx->buffer, tx->buffer, tx->size);
    rx->res = tx->size - HEADER;
    rx->status = PKT_STATUS_DONE;
    tx->status = PKT_STATUS_DONE;
    CHECK(messages_task(OPMODE_P25) == 1);

    REQUIRE(messages_count() == 2);
    const struct message *received = messages_get(0);
    const struct message *sent = messages_get(1);
    CHECK(received->direction == MSG_DIR_RX);
    CHECK(std::string(received->body) == "Round trip");
    CHECK(std::string(received->sender) == "123456");
    CHECK(std::string(received->recipient) == "654321");
    CHECK(sent->direction == MSG_DIR_TX);
    CHECK(sent->status == MSG_STATUS_SENT);
    CHECK(messages_task(OPMODE_P25) == 0);
}
