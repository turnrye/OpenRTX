/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>

#include "protocols/DMR/DataHeader.h"
#include "protocols/DMR/IpDatagram.h"

/*
 * An ETSI text message "HELLO" from unit 0x310CE1 to talkgroup 9, as the KY4YI
 * "Specification for DMR SMS/Text Messages" rev 1.0 lays it out: the UDP
 * length is 5 * 2 + 12 = 22. Built, checksums included, by a separate Python
 * script that follows RFC 791 and RFC 768.
 */
static const uint8_t HELLO[] = {
    0x45, 0x00, 0x00, 0x2A, 0x01, 0x02, 0x00, 0x00, 0x40, 0x11, 0x7F,
    0xA6, 0x0C, 0x31, 0x0C, 0xE1, 0xE1, 0x00, 0x00, 0x09, 0x13, 0x98,
    0x13, 0x98, 0x00, 0x16, 0xDC, 0xEB, 0x00, 0x0D, 0x00, 0x0A, 0x00,
    0x48, 0x00, 0x45, 0x00, 0x4C, 0x00, 0x4C, 0x00, 0x4F,
};

static constexpr size_t HELLO_PAYLOAD = 14;
static constexpr uint32_t UNIT = 0x310CE1;
static constexpr uint32_t GROUP = 9;

TEST_CASE("DMR IP addresses", "[dmr][data]")
{
    REQUIRE(dmrIp_address(UNIT, false) == 0x0C310CE1);
    REQUIRE(dmrIp_address(GROUP, true) == 0xE1000009);
    REQUIRE(dmrIp_address(0x1FFFFFF, false) == 0x0CFFFFFF);
}

TEST_CASE("DMR UDP datagram parse", "[dmr][data]")
{
    struct dmrUdpDatagram dg;

    REQUIRE(dmrUdp_parse(HELLO, sizeof(HELLO), &dg) == 0);
    REQUIRE(dg.srcIp == dmrIp_address(UNIT, false));
    REQUIRE(dg.dstIp == dmrIp_address(GROUP, true));
    REQUIRE(dg.srcPort == DMR_PORT_TEXT);
    REQUIRE(dg.dstPort == DMR_PORT_TEXT);
    REQUIRE(dg.ident == 0x0102);
    REQUIRE(dg.length == HELLO_PAYLOAD);
    REQUIRE(dg.payload == &HELLO[28]);

    SECTION("Trailing pad is ignored")
    {
        uint8_t padded[sizeof(HELLO) + 6] = {};

        memcpy(padded, HELLO, sizeof(HELLO));
        REQUIRE(dmrUdp_parse(padded, sizeof(padded), &dg) == 0);
        REQUIRE(dg.length == HELLO_PAYLOAD);
    }

    SECTION("Truncated")
    {
        REQUIRE(dmrUdp_parse(HELLO, sizeof(HELLO) - 1, &dg) == -EMSGSIZE);
        REQUIRE(dmrUdp_parse(HELLO, 19, &dg) == -EMSGSIZE);
    }

    SECTION("Not UDP over IPv4")
    {
        uint8_t bad[sizeof(HELLO)];

        memcpy(bad, HELLO, sizeof(HELLO));
        bad[9] = 6;
        REQUIRE(dmrUdp_parse(bad, sizeof(bad), &dg) == -EPROTO);

        memcpy(bad, HELLO, sizeof(HELLO));
        bad[0] = 0x65;
        REQUIRE(dmrUdp_parse(bad, sizeof(bad), &dg) == -EPROTO);

        memcpy(bad, HELLO, sizeof(HELLO));
        bad[6] = 0x20; // More fragments
        REQUIRE(dmrUdp_parse(bad, sizeof(bad), &dg) == -EPROTO);
    }

    SECTION("UDP length beyond the IP packet")
    {
        uint8_t bad[sizeof(HELLO)];

        memcpy(bad, HELLO, sizeof(HELLO));
        bad[25] = 0x17;
        REQUIRE(dmrUdp_parse(bad, sizeof(bad), &dg) == -EMSGSIZE);
    }
}

TEST_CASE("DMR UDP datagram build", "[dmr][data]")
{
    struct dmrUdpDatagram dg = {};
    uint8_t out[64];

    dg.payload = &HELLO[28];
    dg.length = HELLO_PAYLOAD;
    dg.srcIp = dmrIp_address(UNIT, false);
    dg.dstIp = dmrIp_address(GROUP, true);
    dg.srcPort = DMR_PORT_TEXT;
    dg.dstPort = DMR_PORT_TEXT;
    dg.ident = 0x0102;

    REQUIRE(dmrUdp_build(&dg, out, sizeof(out)) == (int)sizeof(HELLO));
    REQUIRE(memcmp(out, HELLO, sizeof(HELLO)) == 0);
    REQUIRE(dmrUdp_build(&dg, out, sizeof(HELLO) - 1) == -EMSGSIZE);
}

TEST_CASE("DMR compressed UDP header", "[dmr][data]")
{
    struct dmrDataHeader h = {};
    struct dmrUdpDatagram dg;

    h.srcId = UNIT;
    h.dstId = GROUP;

    SECTION("Known ports")
    {
        /* Identification 0xBEEF, radio to group network, text to LIP. */
        static const uint8_t data[] = { 0xBE, 0xEF, 0x02, 0x01, 0x02, 0xAA };

        REQUIRE(dmrUdp_parseCompressed(&h, data, sizeof(data), &dg) == 0);
        REQUIRE(dg.ident == 0xBEEF);
        REQUIRE(dg.srcIp == dmrIp_address(UNIT, false));
        REQUIRE(dg.dstIp == dmrIp_address(GROUP, true));
        REQUIRE(dg.srcPort == DMR_PORT_TEXT);
        REQUIRE(dg.dstPort == DMR_PORT_LIP);
        REQUIRE(dg.length == 1);
        REQUIRE(dg.payload[0] == 0xAA);
    }

    SECTION("Both ports in extended headers")
    {
        /* USB network source, radio destination. */
        static const uint8_t data[] = { 0x00, 0x01, 0x10, 0x00, 0x00,
                                        0x0F, 0xA7, 0x0F, 0xA1 };

        REQUIRE(dmrUdp_parseCompressed(&h, data, sizeof(data), &dg) == 0);
        REQUIRE(dg.srcIp == ((13u << 24) | UNIT));
        REQUIRE(dg.dstIp == ((12u << 24) | GROUP));
        REQUIRE(dg.srcPort == DMR_PORT_TMS);
        REQUIRE(dg.dstPort == DMR_PORT_LRRP);
        REQUIRE(dg.length == 0);
    }

    SECTION("Destination port alone in the first extended header")
    {
        static const uint8_t data[] = {
            0x00, 0x01, 0x00, 0x01, 0x00, 0x0F, 0xA7
        };

        REQUIRE(dmrUdp_parseCompressed(&h, data, sizeof(data), &dg) == 0);
        REQUIRE(dg.srcPort == DMR_PORT_TEXT);
        REQUIRE(dg.dstPort == DMR_PORT_TMS);
    }

    SECTION("Refused")
    {
        static const uint8_t opcode[] = { 0, 0, 0, 0x81, 0x01 };
        static const uint8_t said[] = { 0, 0, 0x30, 0x01, 0x01 };
        static const uint8_t pid[] = { 0, 0, 0, 0x60, 0x01 };
        static const uint8_t ext[] = { 0, 0, 0, 0x00, 0x01, 0x0F };

        REQUIRE(dmrUdp_parseCompressed(&h, opcode, 5, &dg) == -EPROTO);
        REQUIRE(dmrUdp_parseCompressed(&h, said, 5, &dg) == -EPROTO);
        REQUIRE(dmrUdp_parseCompressed(&h, pid, 5, &dg) == -EPROTO);
        REQUIRE(dmrUdp_parseCompressed(&h, ext, sizeof(ext), &dg) == -EMSGSIZE);
        REQUIRE(dmrUdp_parseCompressed(&h, ext, 4, &dg) == -EMSGSIZE);
    }
}
