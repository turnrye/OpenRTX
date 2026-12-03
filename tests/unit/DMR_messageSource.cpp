/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstring>
#include <string>

#include "core/messages.h"
#include "protocols/DMR/DataControl.h"
#include "protocols/DMR/MessageSource.h"
#include "rtx_packet_stub.h"

/* Reset the inbox and activate it for DMR, as the UI thread would. */
static void setup()
{
    rtxStub_reset();
    messages_init();
    REQUIRE(messages_registerSource(&dmr_text_src) == 0);
    messages_task(OPMODE_DMR);
}

static struct pktDesc rxPacket(struct dmrTextPacket &packet, const char *text,
                               bool group)
{
    memset(&packet, 0, sizeof(packet));
    packet.srcId = 3110002;
    packet.dstId = group ? 91 : 3110001;
    packet.format = DMR_TEXT_TMS;
    packet.group = group;
    strcpy(packet.text, text);

    struct pktDesc desc = {};
    desc.status = PKT_STATUS_DONE;
    desc.buffer = &packet;
    desc.size = sizeof(packet);
    desc.res = DMR_TEXT_PKT_HEADER + strlen(text) + 1;

    return desc;
}

static struct message txMessage(const char *body, const char *to)
{
    struct message msg = {};

    msg.body = body;
    msg.bodyLen = strlen(body);
    msg.mode = OPMODE_DMR;
    strcpy(msg.sender, "N0CALL");
    strcpy(msg.recipient, to);

    return msg;
}

TEST_CASE("dmr_text: source serves the DMR opmode", "[dmr][messages]")
{
    CHECK(dmr_text_src.mode == OPMODE_DMR);
    CHECK(std::string(dmr_text_src.broadcastAddr) == "#16777215");
    CHECK(strlen(dmr_text_src.broadcastAddr) < MSG_ADDR_MAX_LEN);
}

TEST_CASE("dmr_text: a received text is filed in the inbox", "[dmr][messages]")
{
    setup();
    struct dmrTextPacket packet;

    SECTION("To this radio")
    {
        struct pktDesc desc = rxPacket(packet, "Grüße", false);
        REQUIRE(dmr_text_src.processRx(&desc) == 0);
        const struct message *msg = messages_get(0);
        CHECK(std::string(msg->body) == "Grüße");
        CHECK(std::string(msg->sender) == "3110002");
        CHECK(std::string(msg->recipient) == "3110001");
        CHECK(msg->type == DMR_TEXT_TMS);
        CHECK(msg->mode == OPMODE_DMR);
        CHECK(msg->direction == MSG_DIR_RX);
    }

    SECTION("To a group")
    {
        struct pktDesc desc = rxPacket(packet, "Hi all", true);
        REQUIRE(dmr_text_src.processRx(&desc) == 0);
        CHECK(std::string(messages_get(0)->recipient) == "#91");
    }

    SECTION("Malformed")
    {
        struct pktDesc desc = rxPacket(packet, "Hi", false);
        desc.res = DMR_TEXT_PKT_HEADER;
        CHECK(dmr_text_src.processRx(&desc) == -EINVAL);
        desc.res = DMR_TEXT_PKT_HEADER + 2; // No terminator within
        CHECK(dmr_text_src.processRx(&desc) == -EPROTO);
        CHECK(messages_count() == 0);
    }
}

TEST_CASE("dmr_text: an outgoing text is formatted", "[dmr][messages]")
{
    struct dmrTextPacket packet;
    struct pktDesc desc = {};
    desc.buffer = &packet;
    desc.size = sizeof(packet);

    SECTION("To a radio: confirmed, rate 3/4")
    {
        struct message msg = txMessage("Hello", "3110002");
        REQUIRE(dmr_text_src.formatTx(&msg, &desc) == 0);
        CHECK(packet.dstId == 3110002);
        CHECK(packet.group == 0);
        CHECK(packet.confirmed == 1);
        CHECK(packet.rate == DMR_RATE_3_4);
        CHECK(packet.format == DMR_TEXT_ETSI);
        CHECK(std::string(packet.text) == "Hello");
        CHECK(desc.size == DMR_TEXT_PKT_HEADER + 6);
    }

    SECTION("To a group: unconfirmed, rate 1/2, in the format asked")
    {
        struct message msg = txMessage("Hello", "#91");
        msg.type = DMR_TEXT_TMS;
        REQUIRE(dmr_text_src.formatTx(&msg, &desc) == 0);
        CHECK(packet.dstId == 91);
        CHECK(packet.group == 1);
        CHECK(packet.confirmed == 0);
        CHECK(packet.rate == DMR_RATE_1_2);
        CHECK(packet.format == DMR_TEXT_TMS);
    }

    SECTION("Refusals")
    {
        struct message msg = txMessage("Hello", "W1AW");
        CHECK(dmr_text_src.formatTx(&msg, &desc) == -EINVAL);
        strcpy(msg.recipient, "#0");
        CHECK(dmr_text_src.formatTx(&msg, &desc) == -EINVAL);
        strcpy(msg.recipient, "16777216");
        CHECK(dmr_text_src.formatTx(&msg, &desc) == -EINVAL);
        strcpy(msg.recipient, "91");
        msg.type = 7;
        CHECK(dmr_text_src.formatTx(&msg, &desc) == -ENOTSUP);
        msg.type = 0;
        std::string longText(DMR_TEXT_MAX_OCTETS, 'x');
        msg.body = longText.c_str();
        msg.bodyLen = longText.size();
        CHECK(dmr_text_src.formatTx(&msg, &desc) == -EMSGSIZE);
    }
}
