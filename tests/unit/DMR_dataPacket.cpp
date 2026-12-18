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
#include "protocols/DMR/DataPacket.h"

/*
 * Data blocks, ETSI TS 102 361-1 clause 8.2.2. The message CRCs and CRC-9s
 * were computed by a separate bit-serial Python implementation of clauses
 * B.3.9 and B.3.10, and the message CRCs agree with the one in OAT
 * (oat.dmr_fec.crc32_octets) and with the one in the KY4YI "Specification for
 * DMR SMS/Text Messages" rev 1.0 (itu_crc32), written for interoperation with
 * commercial radios. The CRC-9 code also checks the rate 3/4 confirmed blocks
 * of real off-air Motorola data.
 */
static constexpr size_t B12 = DMR_BLOCK_1_2_LENGTH;
static constexpr size_t B34 = DMR_BLOCK_3_4_LENGTH;

/* "OpenRTX data test, rate one half!": unconfirmed rate 1/2, 11 pad octets. */
static const char UNCONFIRMED_TEXT[] = "OpenRTX data test, rate one half!";
static const uint8_t UNCONFIRMED[][B12] = {
    { 0x4F, 0x70, 0x65, 0x6E, 0x52, 0x54, 0x58, 0x20, 0x64, 0x61, 0x74, 0x61 },
    { 0x20, 0x74, 0x65, 0x73, 0x74, 0x2C, 0x20, 0x72, 0x61, 0x74, 0x65, 0x20 },
    { 0x6F, 0x6E, 0x65, 0x20, 0x68, 0x61, 0x6C, 0x66, 0x21, 0x00, 0x00, 0x00 },
    { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x15, 0xFA, 0x9F, 0x32 },
};

/*
 * Confirmed rate 3/4, one block of 9 octets and 3 pad octets: the shape of
 * the real Motorola data, with made-up content.
 */
static const uint8_t CONFIRMED_3_4_DATA[] = { 0x20, 0x05, 0x31, 0x32, 0x33,
                                              0x34, 0x35, 0x00, 0x00 };
static const uint8_t CONFIRMED_3_4[][B34] = {
    { 0x01, 0xF0, 0x20, 0x05, 0x31, 0x32, 0x33, 0x34, 0x35, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x3B, 0xDE, 0xC4, 0x79 },
};

/* "Confirmed 1/2!": confirmed rate 1/2, two blocks, 2 pad octets. */
static const char CONFIRMED_TEXT[] = "Confirmed 1/2!";
static const uint8_t CONFIRMED_1_2[][B12] = {
    { 0x01, 0x30, 0x43, 0x6F, 0x6E, 0x66, 0x69, 0x72, 0x6D, 0x65, 0x64, 0x20 },
    { 0x03, 0xCE, 0x31, 0x2F, 0x32, 0x21, 0x00, 0x00, 0x34, 0xFD, 0xE5, 0x17 },
};

static constexpr uint32_t UNIT_A = 0x001234;
static constexpr uint32_t UNIT_B = 0x310CE1;

static struct dmrDataHeader
packetHeader(const uint8_t format, const uint8_t blocks, const uint8_t pad)
{
    struct dmrDataHeader h = {};

    h.format = format;
    h.sap = DMR_SAP_IP;
    h.dstId = UNIT_A;
    h.srcId = UNIT_B;
    h.blocks = blocks;
    h.padOctets = pad;
    h.fullMessage = 1;
    h.response = (format == DMR_DPF_CONFIRMED) ? 1 : 0;
    h.sendSeq = 5;
    h.fsn = (format == DMR_DPF_CONFIRMED) ? 8 : 0;

    return h;
}

static void requirePayload(const struct dmrDataPacket &p, const void *expected,
                           const size_t length)
{
    const uint8_t *payload = nullptr;
    size_t got = 0;

    REQUIRE(dmrDataPacket_finish(&p, &payload, &got) == 0);
    REQUIRE(got == length);
    REQUIRE(memcmp(payload, expected, length) == 0);
}

TEST_CASE("DMR message CRC", "[dmr][data]")
{
    uint8_t crc[DMR_MESSAGE_CRC_LENGTH];
    const uint8_t zeros[12] = {};

    /* Zero register, no inversion: zeros give zero. */
    dmrData_messageCrc(zeros, sizeof(zeros), crc);
    REQUIRE(memcmp(crc, "\0\0\0\0", 4) == 0);

    /* Least significant octet first. */
    dmrData_messageCrc(UNCONFIRMED[0], 4 * B12 - 4, crc);
    REQUIRE(crc[0] == 0x15);
    REQUIRE(crc[3] == 0x32);
}

TEST_CASE("DMR unconfirmed packet reassembly", "[dmr][data]")
{
    static struct dmrDataPacket p;
    struct dmrDataHeader h = packetHeader(DMR_DPF_UNCONFIRMED, 4, 11);
    size_t length = strlen(UNCONFIRMED_TEXT);

    REQUIRE(dmrDataPacket_start(&p, &h) == 0);

    SECTION("In order")
    {
        for (size_t i = 0; i < 4; i++) {
            REQUIRE_FALSE(dmrDataPacket_complete(&p));
            REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[i])
                    == 0);
        }

        REQUIRE(dmrDataPacket_complete(&p));
        requirePayload(p, UNCONFIRMED_TEXT, length);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[0])
                == -ERANGE);
    }

    SECTION("Swapped blocks fail the message CRC")
    {
        const uint8_t *payload;
        size_t got;

        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[1]);
        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[0]);
        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[2]);
        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[3]);
        REQUIRE(dmrDataPacket_finish(&p, &payload, &got) == -EBADMSG);
    }

    SECTION("A lost block leaves the packet incomplete")
    {
        const uint8_t *payload;
        size_t got;

        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[0]);
        REQUIRE(dmrDataPacket_skipBlock(&p) == 0);
        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[2]);
        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[3]);
        REQUIRE_FALSE(dmrDataPacket_complete(&p));
        REQUIRE(dmrDataPacket_finish(&p, &payload, &got) == -EAGAIN);
        REQUIRE(dmrDataPacket_skipBlock(&p) == -ERANGE);
    }

    SECTION("A corrupted bit fails the message CRC")
    {
        uint8_t bad[B12];
        const uint8_t *payload;
        size_t got;

        memcpy(bad, UNCONFIRMED[2], B12);
        bad[5] ^= 0x10;
        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[0]);
        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[1]);
        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, bad);
        dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[3]);
        REQUIRE(dmrDataPacket_finish(&p, &payload, &got) == -EBADMSG);
    }

    SECTION("The rate cannot change within a packet")
    {
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[0]) == 0);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_3_4, CONFIRMED_3_4[0])
                == -EINVAL);
    }
}

TEST_CASE("DMR confirmed packet reassembly", "[dmr][data]")
{
    static struct dmrDataPacket p;
    struct dmrDataHeader h = packetHeader(DMR_DPF_CONFIRMED, 2, 2);
    size_t length = strlen(CONFIRMED_TEXT);

    REQUIRE(dmrDataPacket_start(&p, &h) == 0);

    SECTION("Out of order, by serial number")
    {
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, CONFIRMED_1_2[1])
                == 0);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, CONFIRMED_1_2[1])
                == -EALREADY);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, CONFIRMED_1_2[0])
                == 0);
        requirePayload(p, CONFIRMED_TEXT, length);
    }

    SECTION("A block failing its CRC-9 is dropped and asked for again")
    {
        uint8_t bad[B12];
        struct dmrDataHeader resp;
        uint8_t flags[DMR_RETRY_FLAGS_LENGTH];

        memcpy(bad, CONFIRMED_1_2[0], B12);
        bad[7] ^= 0x01;
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, bad) == -EBADMSG);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, CONFIRMED_1_2[1])
                == 0);
        REQUIRE_FALSE(dmrDataPacket_complete(&p));

        REQUIRE(dmrDataPacket_buildResponse(&p, UNIT_A, false, &resp, flags)
                == 1);
        REQUIRE(resp.format == DMR_DPF_RESPONSE);
        REQUIRE(resp.respClass == DMR_RESPONSE_SACK);
        REQUIRE(resp.respStatus == 5);
        REQUIRE(resp.dstId == UNIT_B);
        REQUIRE(resp.srcId == UNIT_A);
        REQUIRE(flags[0] == 0xFE);
        for (size_t i = 1; i < DMR_RETRY_FLAGS_LENGTH; i++)
            REQUIRE(flags[i] == 0xFF);

        /* The retry flags go out as one unconfirmed rate 1/2 block. */
        uint8_t rdata[B12];
        struct dmrDataPacket back;
        REQUIRE(dmrData_buildBlocks(&resp, DMR_RATE_1_2, flags, sizeof(flags),
                                    rdata, sizeof(rdata))
                == 1);
        REQUIRE(resp.blocks == 1);
        REQUIRE(resp.padOctets == 0);
        REQUIRE(dmrDataPacket_start(&back, &resp) == 0);
        REQUIRE(dmrDataPacket_addBlock(&back, DMR_RATE_1_2, rdata) == 0);
        requirePayload(back, flags, sizeof(flags));

        /* The resent block completes the packet. */
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, CONFIRMED_1_2[0])
                == 0);
        requirePayload(p, CONFIRMED_TEXT, length);
        REQUIRE(dmrDataPacket_buildResponse(&p, UNIT_A, true, &resp, flags)
                == 0);
        REQUIRE(resp.respClass == DMR_RESPONSE_ACK);
        REQUIRE(resp.respType == DMR_ACK_TYPE);
    }

    SECTION("A serial number beyond the packet is refused")
    {
        uint8_t block[B12];
        struct dmrDataHeader one = packetHeader(DMR_DPF_CONFIRMED, 1, 0);

        REQUIRE(dmrDataPacket_start(&p, &one) == 0);
        memcpy(block, CONFIRMED_1_2[1], B12);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, block) == -ERANGE);
    }

    SECTION("Good blocks with a bad message CRC are refused")
    {
        struct dmrDataHeader resp;
        uint8_t flags[DMR_RETRY_FLAGS_LENGTH];
        uint8_t blocks[2 * B12];
        uint8_t text[16];

        /* Rebuild with a different payload, then mix the blocks. */
        memcpy(text, CONFIRMED_TEXT, length);
        text[0] = 'c';
        struct dmrDataHeader other = packetHeader(DMR_DPF_CONFIRMED, 0, 0);
        REQUIRE(dmrData_buildBlocks(&other, DMR_RATE_1_2, text, length, blocks,
                                    sizeof(blocks))
                == 2);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, blocks) == 0);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, CONFIRMED_1_2[1])
                == 0);
        const uint8_t *payload;
        size_t got;
        bool crcOk = dmrDataPacket_finish(&p, &payload, &got) == 0;
        REQUIRE_FALSE(crcOk);
        REQUIRE(dmrDataPacket_buildResponse(&p, UNIT_A, crcOk, &resp, flags)
                == 0);
        REQUIRE(resp.respClass == DMR_RESPONSE_NACK);
        REQUIRE(resp.respType == DMR_NACK_PACKET_CRC);

        /* A message CRC of another kind, such as MNIS's, that passed. */
        REQUIRE(dmrDataPacket_buildResponse(&p, UNIT_A, true, &resp, flags)
                == 0);
        REQUIRE(resp.respClass == DMR_RESPONSE_ACK);
    }
}

TEST_CASE("DMR confirmed rate 3/4 with a proprietary header", "[dmr][data]")
{
    static struct dmrDataPacket p;
    struct dmrDataHeader h = packetHeader(DMR_DPF_CONFIRMED, 2, 3);
    struct dmrDataHeader prop = {};

    h.sap = DMR_SAP_PROPRIETARY;
    prop.format = DMR_DPF_PROPRIETARY;
    prop.mfid = 0x10;

    REQUIRE(dmrDataPacket_start(&p, &h) == 0);
    REQUIRE(dmrDataPacket_addHeader(&p, &h) == -ENOTSUP);
    REQUIRE(dmrDataPacket_addHeader(&p, &prop) == 0);
    REQUIRE(dmrDataPacket_addHeader(&p, &prop) == -EPROTO);
    REQUIRE(p.hasProprietary == 1);
    REQUIRE(p.proprietary.mfid == 0x10);
    REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_3_4, CONFIRMED_3_4[0]) == 0);
    REQUIRE(dmrDataPacket_complete(&p));
    requirePayload(p, CONFIRMED_3_4_DATA, sizeof(CONFIRMED_3_4_DATA));
}

TEST_CASE("DMR packet start and limits", "[dmr][data]")
{
    static struct dmrDataPacket p;

    SECTION("Headers that start no packet")
    {
        struct dmrDataHeader h = packetHeader(DMR_DPF_UNCONFIRMED, 0, 0);
        REQUIRE(dmrDataPacket_start(&p, &h) == -EINVAL);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[0])
                == -EPROTO);

        h = packetHeader(DMR_DPF_PROPRIETARY, 1, 0);
        REQUIRE(dmrDataPacket_start(&p, &h) == -ENOTSUP);

        h = packetHeader(DMR_DPF_RAW, 0, 0);
        REQUIRE(dmrDataPacket_start(&p, &h) == -ENOTSUP);
    }

    SECTION("Too many blocks for the buffer")
    {
        /* 65 rate 1/2 blocks are over DMR_DATA_MAX_OCTETS. */
        struct dmrDataHeader h = packetHeader(DMR_DPF_UNCONFIRMED, 65, 0);
        REQUIRE(dmrDataPacket_start(&p, &h) == 0);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[0])
                == -EINVAL);

        h.blocks = 64;
        REQUIRE(dmrDataPacket_start(&p, &h) == 0);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, UNCONFIRMED[0]) == 0);
    }

    SECTION("Building past the limits")
    {
        static uint8_t payload[DMR_DATA_MAX_OCTETS];
        static uint8_t blocks[2 * DMR_DATA_MAX_OCTETS];
        struct dmrDataHeader h = packetHeader(DMR_DPF_UNCONFIRMED, 0, 0);

        size_t most = DMR_DATA_MAX_OCTETS - DMR_MESSAGE_CRC_LENGTH;
        REQUIRE(dmrData_buildBlocks(&h, DMR_RATE_1_2, payload, most, blocks,
                                    sizeof(blocks))
                == 64);
        REQUIRE(dmrData_buildBlocks(&h, DMR_RATE_1_2, payload, most + 1, blocks,
                                    sizeof(blocks))
                == -EMSGSIZE);
        REQUIRE(dmrData_buildBlocks(&h, DMR_RATE_1_2, payload, 20, blocks, B12)
                == -EMSGSIZE);

        /* Short data: 6-bit appended blocks. */
        struct dmrDataHeader dd = {};
        dd.format = DMR_DPF_DEFINED;
        REQUIRE(dmrData_buildBlocks(&dd, DMR_RATE_1_2, payload, most, blocks,
                                    sizeof(blocks))
                == -EMSGSIZE);
    }
}

TEST_CASE("DMR packet round trips", "[dmr][data]")
{
    static struct dmrDataPacket p;
    static uint8_t payload[300];
    static uint8_t blocks[2 * DMR_DATA_MAX_OCTETS];
    const uint8_t formats[] = { DMR_DPF_UNCONFIRMED, DMR_DPF_CONFIRMED,
                                DMR_DPF_DEFINED };
    const enum dmrDataRate rates[] = { DMR_RATE_1_2, DMR_RATE_3_4, DMR_RATE_1 };
    const size_t lengths[] = { 0, 1, 7, 8, 9, 20, 21, 22, 23, 100, 299 };

    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (i * 37 + 11) & 0xFF;

    for (uint8_t format : formats) {
        for (enum dmrDataRate rate : rates) {
            for (size_t length : lengths) {
                struct dmrDataHeader h = packetHeader(format, 0, 0);
                h.sap = (format == DMR_DPF_DEFINED) ? DMR_SAP_SHORT_DATA :
                                                      DMR_SAP_IP;
                h.response = (format != DMR_DPF_UNCONFIRMED) ? 1 : 0;

                int count = dmrData_buildBlocks(&h, rate, payload, length,
                                                blocks, sizeof(blocks));
                REQUIRE(count > 0);

                /* Through the header octets, as on the air. */
                uint8_t octets[DMR_DATA_HEADER_LENGTH];
                struct dmrDataHeader rx;
                REQUIRE(dmrDataHeader_build(&h, octets) == 0);
                REQUIRE(dmrDataHeader_parse(octets, &rx) == 0);
                REQUIRE(dmrDataPacket_start(&p, &rx) == 0);

                size_t size = (rate == DMR_RATE_1_2) ? B12 :
                              (rate == DMR_RATE_3_4) ? B34 :
                                                       DMR_BLOCK_1_LENGTH;

                /* Confirmed blocks may come in any order: reverse them. */
                for (int n = 0; n < count; n++) {
                    int k = (format == DMR_DPF_UNCONFIRMED) ? n : count - 1 - n;
                    REQUIRE(dmrDataPacket_addBlock(&p, rate, &blocks[k * size])
                            == 0);
                }

                requirePayload(p, payload, length);
            }
        }
    }
}

TEST_CASE("DMR long confirmed packet is acknowledged", "[dmr][data]")
{
    static struct dmrDataPacket p;
    static uint8_t payload[700];
    static uint8_t blocks[2 * DMR_DATA_MAX_OCTETS];

    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = (i * 13 + 5) & 0xFF;

    /* More blocks than a selective response's flags can list. */
    struct dmrDataHeader h = packetHeader(DMR_DPF_CONFIRMED, 0, 0);
    int count = dmrData_buildBlocks(&h, DMR_RATE_1_2, payload, sizeof(payload),
                                    blocks, sizeof(blocks));
    REQUIRE(count > (DMR_RETRY_FLAGS_LENGTH * 8));

    uint8_t octets[DMR_DATA_HEADER_LENGTH];
    struct dmrDataHeader rx;
    REQUIRE(dmrDataHeader_build(&h, octets) == 0);
    REQUIRE(dmrDataHeader_parse(octets, &rx) == 0);
    REQUIRE(dmrDataPacket_start(&p, &rx) == 0);

    struct dmrDataHeader resp;
    uint8_t flags[DMR_RETRY_FLAGS_LENGTH];

    SECTION("Missing blocks cannot be listed")
    {
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, blocks) == 0);
        REQUIRE(dmrDataPacket_buildResponse(&p, UNIT_A, false, &resp, flags)
                == -E2BIG);
    }

    SECTION("A complete packet is acknowledged")
    {
        for (int n = 0; n < count; n++)
            REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, &blocks[n * B12])
                    == 0);

        requirePayload(p, payload, sizeof(payload));
        REQUIRE(dmrDataPacket_buildResponse(&p, UNIT_A, true, &resp, flags)
                == 0);
        REQUIRE(resp.respClass == DMR_RESPONSE_ACK);
    }
}

TEST_CASE("DMR packet sent by the HR_C6000 on the bench", "[dmr][data]")
{
    /*
     * Unconfirmed IP data, 1234567 to group 91, "OpenRTX data TX!": the chip
     * sent this header and these blocks, and OAT decoded them clean. The
     * chip adds the header CRC itself but not the message CRC.
     */
    static const uint8_t header[] = { 0x82, 0x44, 0x00, 0x00, 0x5B, 0x12,
                                      0xD6, 0x87, 0x82, 0x00, 0x75, 0xFE };
    static const uint8_t last[] = { 0x20, 0x54, 0x58, 0x21, 0x00, 0x00,
                                    0x00, 0x00, 0x8B, 0xC6, 0x6F, 0x9E };
    static const char payload[] = "OpenRTX data TX!";
    struct dmrDataHeader h = {};
    uint8_t blocks[2 * B12];
    uint8_t octets[DMR_DATA_HEADER_LENGTH];

    h.format = DMR_DPF_UNCONFIRMED;
    h.sap = DMR_SAP_IP;
    h.group = 1;
    h.fullMessage = 1;
    h.dstId = 91;
    h.srcId = 1234567;

    REQUIRE(dmrData_buildBlocks(&h, DMR_RATE_1_2, (const uint8_t *)payload,
                                strlen(payload), blocks, sizeof(blocks))
            == 2);
    REQUIRE(dmrDataHeader_build(&h, octets) == 0);
    REQUIRE(memcmp(octets, header, sizeof(header)) == 0);
    REQUIRE(memcmp(&blocks[B12], last, sizeof(last)) == 0);
}
