/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <string>

#include "core/messages.h"
#include "protocols/DMR/MessageSource.h"
#include "protocols/M17/MessageSource.h"
#include "protocols/P25/MessageSource.h"
#include "protocols/P25/p25.h"
#include "rtx_packet_stub.h"

/*
 * Built with the Linux target's configuration and no CONFIG_MESSAGES_*
 * overrides, so the source table has the size a radio enabling all three
 * message protocols gets.
 */

/* Register every source, as the UI thread does at startup. */
static void setup()
{
    rtxStub_reset();
    messages_init();
    REQUIRE(messages_registerSource(&m17_sms_src) == 0);
    REQUIRE(messages_registerSource(&dmr_text_src) == 0);
    REQUIRE(messages_registerSource(&p25_sms_src) == 0);
}

static struct message rxMessage(uint8_t mode, const char *to)
{
    struct message msg;

    memset(&msg, 0, sizeof(msg));
    msg.mode = mode;
    strcpy(msg.sender, "1");
    strcpy(msg.recipient, to);

    return msg;
}

TEST_CASE("messages: M17, DMR and P25 sources all register",
          "[messages][m17][dmr][p25]")
{
    setup();

    messages_task(OPMODE_M17);
    CHECK(messages_canCompose(OPMODE_M17));
    CHECK(messages_canCompose(OPMODE_DMR));
    CHECK(messages_canCompose(OPMODE_P25));
}

TEST_CASE("messages: each mode answers its own broadcast address",
          "[messages][m17][dmr][p25]")
{
    setup();

    REQUIRE(messages_broadcastAddr(OPMODE_M17) != nullptr);
    REQUIRE(messages_broadcastAddr(OPMODE_DMR) != nullptr);
    REQUIRE(messages_broadcastAddr(OPMODE_P25) != nullptr);
    CHECK(std::string(messages_broadcastAddr(OPMODE_M17)) == "ALL");
    CHECK(std::string(messages_broadcastAddr(OPMODE_DMR)) == "#16777215");
    CHECK(std::string(messages_broadcastAddr(OPMODE_P25))
          == P25_BROADCAST_ADDR);
}

TEST_CASE("messages: a P25 SMS to the broadcast LLID shows as broadcast",
          "[messages][p25]")
{
    setup();

    struct message msg = rxMessage(OPMODE_P25, P25_BROADCAST_ADDR);
    CHECK(messages_isBroadcast(&msg));

    strcpy(msg.recipient, "123456");
    CHECK_FALSE(messages_isBroadcast(&msg));

    /* Another mode's broadcast address is just an address. */
    strcpy(msg.recipient, "#16777215");
    CHECK_FALSE(messages_isBroadcast(&msg));

    struct message dmr = rxMessage(OPMODE_DMR, P25_BROADCAST_ADDR);
    CHECK_FALSE(messages_isBroadcast(&dmr));
}
