/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <string>
#include "protocols/P25/SmsPacket.hpp"

using namespace P25;

TEST_CASE("P25 smsPacket: format/getText round trip", "[p25][sms]")
{
    uint8_t buffer[825];

    struct Case
    {
        const char *text;
    } cases[] = {
        { "Hello" },
        { "CQ CQ de test" },
        { "héllo wörld — ñandú" },
        { "漢字テスト" },
    };

    for (const auto &c : cases) {
        size_t len = smsPacket_format(c.text, strlen(c.text), buffer,
                                      sizeof(buffer), 123456, 16777215);
        REQUIRE(len > 0);

        char out[822];
        size_t textLen = smsPacket_getText(buffer, len, out, sizeof(out));
        CHECK(textLen == strlen(c.text));
        CHECK(std::string(out) == c.text);
    }
}

TEST_CASE("P25 smsPacket: encapsulation fields", "[p25][sms]")
{
    uint8_t buffer[825];
    size_t len = smsPacket_format("Hello", 5, buffer, sizeof(buffer), 0x112233,
                                  0x445566);
    REQUIRE(len == 2 + 20 + 8 + 6 + 10);

    // SNDCP
    CHECK(buffer[0] == 0x00);
    CHECK(buffer[1] == 0x00);

    // IPv4: proto 17, addresses 10.<id>
    const uint8_t *ip = buffer + 2;
    CHECK(ip[0] == 0x45);
    CHECK(ip[9] == 17);
    CHECK(ip[12] == 10);
    CHECK(((ip[13] << 16) | (ip[14] << 8) | ip[15]) == 0x112233);
    CHECK(ip[16] == 10);
    CHECK(((ip[17] << 16) | (ip[18] << 8) | ip[19]) == 0x445566);

    // IPv4 header checksum verifies to zero.
    uint32_t sum = 0;
    for (unsigned i = 0; i < 20; i += 2)
        sum += (ip[i] << 8) | ip[i + 1];
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    CHECK((sum & 0xFFFF) == 0xFFFF);

    // UDP port 4007, TMS UCS-2 LE payload
    const uint8_t *udp = ip + 20;
    CHECK(((udp[0] << 8) | udp[1]) == 4007);
    CHECK(((udp[2] << 8) | udp[3]) == 4007);
    const uint8_t *tms = udp + 8;
    CHECK(((tms[0] << 8) | tms[1]) == 1 + 1 + 2 + 10); // after length field
    CHECK(tms[2] == 0x00);                             // simple text
    CHECK(tms[3] == 0x00);                             // no address
    CHECK((tms[4] & 0x80) != 0);                       // encoding follows
    CHECK((tms[5] & 0x1F) == 0x04);                    // UCS-2 LE
    CHECK(tms[6] == 'H');
    CHECK(tms[7] == 0x00);
    CHECK(tms[14] == 'o');
    CHECK(tms[15] == 0x00);
}

TEST_CASE("P25 smsPacket: rejects what it cannot carry", "[p25][sms]")
{
    uint8_t buffer[825];

    CHECK(smsPacket_format("", 0, buffer, sizeof(buffer), 1, 2) == 0);
    CHECK(smsPacket_format("Hello", 5, nullptr, sizeof(buffer), 1, 2) == 0);

    // Exactly-fitting capacity passes, one byte short fails.
    size_t fit = smsPacket_format("Hello", 5, buffer, 46, 1, 2);
    CHECK(fit == 46);
    CHECK(smsPacket_format("Hello", 5, buffer, 45, 1, 2) == 0);

    // Beyond UCS-2 (4-byte UTF-8) is rejected.
    const char *emoji = "hi \xF0\x9F\x98\x80";
    CHECK(smsPacket_format(emoji, strlen(emoji), buffer, sizeof(buffer), 1,
                           2) == 0);

    // Malformed UTF-8 is rejected.
    const char *broken = "hi \xC3";
    CHECK(smsPacket_format(broken, strlen(broken), buffer, sizeof(buffer), 1,
                           2) == 0);
}

TEST_CASE("P25 smsPacket: permissive parse of received payloads",
          "[p25][sms]")
{
    uint8_t buffer[825];
    size_t len = smsPacket_format("Hello", 5, buffer, sizeof(buffer), 1, 2);
    REQUIRE(len > 0);

    char out[822];

    // Truncation at a character boundary.
    CHECK(smsPacket_getText(buffer, len, out, 4) == 3);
    CHECK(std::string(out) == "Hel");

    // Garbage never parses.
    uint8_t junk[64];
    memset(junk, 0xA5, sizeof(junk));
    CHECK(smsPacket_getText(junk, sizeof(junk), out, sizeof(out)) == 0);

    // Short payloads never parse.
    CHECK(smsPacket_getText(buffer, 10, out, sizeof(out)) == 0);

    // A UDP length shorter than the buffer is honoured as a bound:
    // clip the declared datagram to zero text.
    uint8_t clipped[825];
    memcpy(clipped, buffer, len);
    clipped[2 + 20 + 4] = 0x00; // UDP length = 8: header only
    clipped[2 + 20 + 5] = 0x08;
    CHECK(smsPacket_getText(clipped, len, out, sizeof(out)) == 0);
}
