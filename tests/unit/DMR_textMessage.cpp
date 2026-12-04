/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <string>

#include "protocols/DMR/DataHeader.h"
#include "protocols/DMR/DataPacket.h"
#include "protocols/DMR/IpDatagram.h"
#include "protocols/DMR/TextMessage.h"

/*
 * "HELLO" in the two UDP formats of the KY4YI "Specification for DMR
 * SMS/Text Messages" rev 1.0. TMS: length 5 * 2 + 8 = 18, header 0xA0, no
 * address, sequence 3 | 0x80, 0x04, CR LF and the text in UTF-16LE. ETSI: CR
 * LF and the text in UTF-16BE, as ETSI TS 102 361-3 clause 5.7.1 requires.
 */
static const uint8_t TMS_HELLO[] = {
    0x00, 0x12, 0xA0, 0x00, 0x83, 0x04, 0x0D, 0x00, 0x0A, 0x00,
    0x48, 0x00, 0x45, 0x00, 0x4C, 0x00, 0x4C, 0x00, 0x4F, 0x00,
};
static const uint8_t ETSI_HELLO[] = {
    0x00, 0x0D, 0x00, 0x0A, 0x00, 0x48, 0x00,
    0x45, 0x00, 0x4C, 0x00, 0x4C, 0x00, 0x4F,
};

/* "OpenRTX 73", 7-bit codes packed most significant bit first. */
static const uint8_t SEVEN_BIT[] = { 0x9F, 0xC3, 0x2E, 0xEA, 0x55,
                                     0x2C, 0x20, 0x6E, 0xCC };

/* "Grüße 😀" in UTF-16LE, a surrogate pair at the end; Python's encoder. */
static const uint8_t UTF16LE[] = { 0x47, 0x00, 0x72, 0x00, 0xFC, 0x00,
                                   0xDF, 0x00, 0x65, 0x00, 0x20, 0x00,
                                   0x3D, 0xD8, 0x00, 0xDE };
static const char UTF16LE_TEXT[] = "Grüße 😀";

static struct dmrUdpDatagram datagram(const uint16_t port, const uint8_t *data,
                                      const size_t length)
{
    struct dmrUdpDatagram dg = {};

    dg.payload = data;
    dg.length = length;
    dg.srcPort = port;
    dg.dstPort = port;

    return dg;
}

static std::string definedText(const uint8_t format, const uint8_t *data,
                               const size_t length, int *ret = nullptr)
{
    struct dmrDataHeader h = {};
    char text[64];

    h.format = DMR_DPF_DEFINED;
    h.ddFormat = format;
    int r = dmrText_parseDefined(&h, data, length, text, sizeof(text));
    if (ret != nullptr)
        *ret = r;

    return std::string(text);
}

TEST_CASE("DMR TMS text messages", "[dmr][data]")
{
    char text[32];
    uint8_t out[64];

    SECTION("Parse")
    {
        auto dg = datagram(DMR_PORT_TMS, TMS_HELLO, sizeof(TMS_HELLO));
        REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == 0);
        REQUIRE(std::string(text) == "HELLO");
    }

    SECTION("Build")
    {
        REQUIRE(dmrText_buildTms("HELLO", 3, out, sizeof(out))
                == (int)sizeof(TMS_HELLO));
        REQUIRE(memcmp(out, TMS_HELLO, sizeof(TMS_HELLO)) == 0);
    }

    SECTION("An acknowledgement carries no text")
    {
        static const uint8_t ack[] = { 0x00, 0x03, 0xBF, 0x00, 0x83 };
        auto dg = datagram(DMR_PORT_TMS, ack, sizeof(ack));
        REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == -ENOMSG);
    }

    SECTION("An acknowledgement request")
    {
        uint8_t seq = 0xFF;
        uint8_t asked[sizeof(TMS_HELLO)];
        memcpy(asked, TMS_HELLO, sizeof(asked));

        auto dg = datagram(DMR_PORT_TMS, asked, sizeof(asked));
        REQUIRE(dmrText_tmsAckRequest(&dg, &seq) == -ENOMSG);

        asked[2] = 0xE0;
        REQUIRE(dmrText_tmsAckRequest(&dg, &seq) == 0);
        REQUIRE(seq == 3);
        REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == 0);
        REQUIRE(std::string(text) == "HELLO");

        static const uint8_t ack[] = { 0x00, 0x03, 0xBF, 0x00, 0x0A };
        dg = datagram(DMR_PORT_TMS, ack, sizeof(ack));
        REQUIRE(dmrText_tmsAckRequest(&dg, &seq) == -EPROTO);
        dg = datagram(DMR_PORT_TEXT, asked, sizeof(asked));
        REQUIRE(dmrText_tmsAckRequest(&dg, &seq) == -EPROTO);
    }

    SECTION("Build an acknowledgement")
    {
        static const uint8_t ack10[] = { 0x00, 0x03, 0xBF, 0x00, 0x0A };
        static const uint8_t ack126[] = { 0x00, 0x04, 0xBF, 0x00, 0x9E, 0x60 };

        REQUIRE(dmrText_buildTmsAck(10, out, sizeof(out)) == 5);
        REQUIRE(memcmp(out, ack10, sizeof(ack10)) == 0);
        REQUIRE(dmrText_buildTmsAck(126, out, sizeof(out)) == 6);
        REQUIRE(memcmp(out, ack126, sizeof(ack126)) == 0);
        REQUIRE(dmrText_buildTmsAck(126, out, 5) == -EMSGSIZE);

        auto dg = datagram(DMR_PORT_TMS, ack126, sizeof(ack126));
        REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == -ENOMSG);
    }

    SECTION("An address and no extension chain")
    {
        /* Address of 2 octets, then the text straight away. */
        static const uint8_t msg[] = { 0x00, 0x08, 0xA0, 0x02, 0x31,
                                       0x32, 0x48, 0x00, 0x69, 0x00 };
        auto dg = datagram(DMR_PORT_TMS, msg, sizeof(msg));
        REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == 0);
        REQUIRE(std::string(text) == "Hi");
    }

    SECTION("Malformed")
    {
        static const uint8_t shortMsg[] = { 0x00, 0x01, 0xA0 };
        static const uint8_t address[] = { 0x00, 0x04, 0xA0, 0x09, 0x00 };
        auto dg = datagram(DMR_PORT_TMS, shortMsg, sizeof(shortMsg));
        REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == -EPROTO);
        dg = datagram(DMR_PORT_TMS, address, sizeof(address));
        REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == -EPROTO);
    }
}

TEST_CASE("DMR ETSI text messages", "[dmr][data]")
{
    char text[32];
    uint8_t out[64];

    auto dg = datagram(DMR_PORT_TEXT, ETSI_HELLO, sizeof(ETSI_HELLO));
    REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == 0);
    REQUIRE(std::string(text) == "HELLO");

    REQUIRE(dmrText_buildEtsi("HELLO", out, sizeof(out))
            == (int)sizeof(ETSI_HELLO));
    REQUIRE(memcmp(out, ETSI_HELLO, sizeof(ETSI_HELLO)) == 0);

    SECTION("Without the leading new line")
    {
        dg = datagram(DMR_PORT_TEXT, &ETSI_HELLO[4], sizeof(ETSI_HELLO) - 4);
        REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == 0);
        REQUIRE(std::string(text) == "HELLO");
    }

    SECTION("Cut short to fit")
    {
        REQUIRE(dmrText_parseUdp(&dg, text, 4) == -ENOSPC);
        REQUIRE(std::string(text) == "HEL");
    }

    SECTION("Other ports")
    {
        dg.dstPort = DMR_PORT_LRRP;
        REQUIRE(dmrText_parseUdp(&dg, text, sizeof(text)) == -EPROTO);
    }

    SECTION("Length limits")
    {
        std::string longest(DMR_TEXT_MAX_UNITS, 'x');
        static uint8_t big[512];

        REQUIRE(dmrText_buildEtsi(longest.c_str(), big, sizeof(big))
                == 4 + 2 * DMR_TEXT_MAX_UNITS);
        longest += "x";
        REQUIRE(dmrText_buildEtsi(longest.c_str(), big, sizeof(big))
                == -EMSGSIZE);
        REQUIRE(dmrText_buildTms(longest.c_str(), 0, big, sizeof(big))
                == -EMSGSIZE);
        REQUIRE(dmrText_buildEtsi("HELLO", big, 13) == -EMSGSIZE);
    }
}

TEST_CASE("DMR text through a whole packet", "[dmr][data]")
{
    static struct dmrDataPacket p;
    static uint8_t udp[300];
    static uint8_t ip[340];
    static uint8_t blocks[600];
    struct dmrUdpDatagram dg = {};
    const char message[] = "Meet at the repeater site at 7 pm. 73!";

    int n = dmrText_buildTms(message, 9, udp, sizeof(udp));
    REQUIRE(n > 0);
    dg.payload = udp;
    dg.length = n;
    dg.srcIp = dmrIp_address(0x310CE1, false);
    dg.dstIp = dmrIp_address(0x001234, false);
    dg.srcPort = DMR_PORT_TMS;
    dg.dstPort = DMR_PORT_TMS;
    int ipLength = dmrUdp_build(&dg, ip, sizeof(ip));
    REQUIRE(ipLength > 0);

    struct dmrDataHeader h = {};
    h.format = DMR_DPF_CONFIRMED;
    h.sap = DMR_SAP_IP;
    h.response = 1;
    h.fullMessage = 1;
    h.fsn = 8;
    h.dstId = 0x001234;
    h.srcId = 0x310CE1;
    int count = dmrData_buildBlocks(&h, DMR_RATE_1_2, ip, ipLength, blocks,
                                    sizeof(blocks));
    REQUIRE(count > 0);

    REQUIRE(dmrDataPacket_start(&p, &h) == 0);
    for (int i = 0; i < count; i++) {
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2,
                                       &blocks[i * DMR_BLOCK_1_2_LENGTH])
                == 0);
    }

    const uint8_t *payload;
    size_t length;
    struct dmrUdpDatagram rx;
    char text[DMR_TEXT_MAX_UNITS * 3 + 1];
    REQUIRE(dmrDataPacket_finish(&p, &payload, &length) == 0);
    REQUIRE(dmrUdp_parse(payload, length, &rx) == 0);
    REQUIRE(dmrText_parseUdp(&rx, text, sizeof(text)) == 0);
    REQUIRE(std::string(text) == message);
}

TEST_CASE("DMR defined short data text", "[dmr][data]")
{
    int ret;

    SECTION("7-bit")
    {
        REQUIRE(definedText(DMR_DD_7BIT, SEVEN_BIT, sizeof(SEVEN_BIT))
                == "OpenRTX 73");
    }

    SECTION("BCD stops at a non-digit nibble")
    {
        static const uint8_t bcd[] = { 0x12, 0x34, 0x5F };
        REQUIRE(definedText(DMR_DD_BCD, bcd, sizeof(bcd)) == "12345");
    }

    SECTION("ISO 8859")
    {
        static const uint8_t latin[] = { 'C', 0xE9, 'a', 0x0D, 0x0A, 0x01 };
        REQUIRE(definedText(DMR_DD_ISO8859_1, latin, sizeof(latin))
                == "C\xC3\xA9"
                   "a\n?");
        REQUIRE(definedText(DMR_DD_ISO8859_1 + 1, latin, sizeof(latin))
                == "C?a\n?");
    }

    SECTION("UTF-8, with an invalid sequence")
    {
        static const uint8_t utf8[] = { 'h', 0xC3, 0xA9, 0xC3, 'x', 0x00, 'y' };
        REQUIRE(definedText(DMR_DD_UTF8, utf8, sizeof(utf8)) == "h\xC3\xA9?x");
    }

    SECTION("UTF-16 in each byte order")
    {
        uint8_t be[sizeof(UTF16LE)];
        uint8_t bom[sizeof(UTF16LE) + 2] = { 0xFF, 0xFE };

        for (size_t i = 0; i < sizeof(UTF16LE); i += 2) {
            be[i] = UTF16LE[i + 1];
            be[i + 1] = UTF16LE[i];
        }

        memcpy(&bom[2], UTF16LE, sizeof(UTF16LE));
        REQUIRE(definedText(DMR_DD_UTF16LE, UTF16LE, sizeof(UTF16LE))
                == UTF16LE_TEXT);
        REQUIRE(definedText(DMR_DD_UTF16BE, be, sizeof(be)) == UTF16LE_TEXT);
        REQUIRE(definedText(DMR_DD_UTF16, be, sizeof(be)) == UTF16LE_TEXT);
        REQUIRE(definedText(DMR_DD_UTF16, bom, sizeof(bom)) == UTF16LE_TEXT);
    }

    SECTION("UTF-32 with a byte order mark")
    {
        static const uint8_t utf32[] = { 0xFF, 0xFE, 0x00, 0x00, 0x4F, 0x00,
                                         0x00, 0x00, 0x6B, 0x00, 0x00, 0x00 };
        REQUIRE(definedText(DMR_DD_UTF32, utf32, sizeof(utf32)) == "Ok");
        REQUIRE(definedText(DMR_DD_UTF32LE, &utf32[4], 8) == "Ok");
    }

    SECTION("Binary and reserved formats")
    {
        definedText(DMR_DD_BINARY, SEVEN_BIT, sizeof(SEVEN_BIT), &ret);
        REQUIRE(ret == -ENOTSUP);
        definedText(0x19, SEVEN_BIT, sizeof(SEVEN_BIT), &ret);
        REQUIRE(ret == -ENOTSUP);
    }
}

TEST_CASE("DMR defined short data text round trips", "[dmr][data]")
{
    const uint8_t formats[] = { DMR_DD_ISO8859_1, DMR_DD_UTF8,    DMR_DD_UTF16,
                                DMR_DD_UTF16BE,   DMR_DD_UTF16LE, DMR_DD_UTF32,
                                DMR_DD_UTF32BE,   DMR_DD_UTF32LE };
    uint8_t out[128];
    int n;

    for (uint8_t format : formats) {
        const char *text = (format == DMR_DD_ISO8859_1) ? "Caf\xC3\xA9 73" :
                                                          UTF16LE_TEXT;
        n = dmrText_buildDefined(format, text, out, sizeof(out));
        REQUIRE(n > 0);
        REQUIRE(definedText(format, out, n) == text);
    }

    n = dmrText_buildDefined(DMR_DD_7BIT, "OpenRTX 73", out, sizeof(out));
    REQUIRE(n == (int)sizeof(SEVEN_BIT));
    REQUIRE(memcmp(out, SEVEN_BIT, sizeof(SEVEN_BIT)) == 0);

    n = dmrText_buildDefined(DMR_DD_ISO8859_1, UTF16LE_TEXT, out, sizeof(out));
    REQUIRE(definedText(DMR_DD_ISO8859_1, out, n) == "Grüße ?");

    REQUIRE(dmrText_buildDefined(DMR_DD_BCD, "12", out, sizeof(out))
            == -ENOTSUP);
    REQUIRE(dmrText_buildDefined(DMR_DD_UTF16BE, "HELLO", out, 9) == -EMSGSIZE);
}
