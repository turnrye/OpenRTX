/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>

#include "core/crc.h"
#include "protocols/DMR/DataHeader.h"

/*
 * Data headers, ETSI TS 102 361-1 clause 8.2.1. The CRCs were computed by a
 * separate bit-serial Python implementation of clauses B.3.8 and B.3.12, the
 * same one that checks the headers of real off-air confirmed data. The
 * confirmed and proprietary headers mirror the structure of that traffic: a
 * confirmed header with SAP 9 and 12 pad octets, followed by a Motorola
 * proprietary header, and the acknowledgement that answered it. The
 * addresses and the proprietary data are made up.
 */
static const uint8_t C_HEAD[] = { 0x43, 0x9C, 0x00, 0x12, 0x34, 0x31,
                                  0x0C, 0xE1, 0x82, 0x38, 0x63, 0x22 };
static const uint8_t P_HEAD[] = { 0x1F, 0x10, 0x02, 0x04, 0x11, 0x22,
                                  0x33, 0x00, 0x01, 0x74, 0x45, 0x8E };
static const uint8_t C_RHEAD[] = { 0x01, 0x40, 0x31, 0x0C, 0xE1, 0x00,
                                   0x12, 0x34, 0x00, 0x0B, 0xC0, 0x92 };

/* Group unconfirmed IP data, 17 pad octets so the top POC bit is set. */
static const uint8_t U_HEAD[] = { 0x92, 0x41, 0x00, 0x00, 0x09, 0x31,
                                  0x0C, 0xE1, 0x85, 0x00, 0xFB, 0xE2 };

/* Unconfirmed defined short data to a group, UTF-16BE, 32 pad bits. */
static const uint8_t DD_HEAD[] = { 0x8D, 0xA2, 0x00, 0x00, 0x09, 0x31,
                                   0x0C, 0xE1, 0x51, 0x20, 0xAE, 0x97 };

/* Confirmed status/precoded short data, code 0x2A5, ports 1 and 2. */
static const uint8_t SP_HEAD[] = { 0x4E, 0xA0, 0x00, 0x12, 0x34, 0x31,
                                   0x0C, 0xE1, 0x2A, 0xA5, 0x6C, 0xC8 };

static constexpr uint32_t UNIT_A = 0x001234;
static constexpr uint32_t UNIT_B = 0x310CE1;
static constexpr uint32_t GROUP = 9;

static void requireRoundTrip(const uint8_t *octets)
{
    struct dmrDataHeader header;
    uint8_t built[DMR_DATA_HEADER_LENGTH];

    REQUIRE(dmrDataHeader_parse(octets, &header) == 0);
    REQUIRE(dmrDataHeader_build(&header, built) == 0);
    REQUIRE(memcmp(built, octets, DMR_DATA_HEADER_LENGTH) == 0);
}

TEST_CASE("DMR confirmed data header", "[dmr][data]")
{
    struct dmrDataHeader h;

    REQUIRE(dmrDataHeader_parse(C_HEAD, &h) == 0);
    REQUIRE(h.format == DMR_DPF_CONFIRMED);
    REQUIRE(h.sap == DMR_SAP_PROPRIETARY);
    REQUIRE(h.group == 0);
    REQUIRE(h.response == 1);
    REQUIRE(h.compressed == 0);
    REQUIRE(h.padOctets == 12);
    REQUIRE(h.dstId == UNIT_A);
    REQUIRE(h.srcId == UNIT_B);
    REQUIRE(h.fullMessage == 1);
    REQUIRE(h.blocks == 2);
    REQUIRE(h.resync == 0);
    REQUIRE(h.sendSeq == 3);
    REQUIRE(h.fsn == 8);
    REQUIRE(dmrDataHeader_confirmedBlocks(&h));
    requireRoundTrip(C_HEAD);
}

TEST_CASE("DMR proprietary data header", "[dmr][data]")
{
    static const uint8_t data[] = { 0x02, 0x04, 0x11, 0x22,
                                    0x33, 0x00, 0x01, 0x74 };
    struct dmrDataHeader h;

    REQUIRE(dmrDataHeader_parse(P_HEAD, &h) == 0);
    REQUIRE(h.format == DMR_DPF_PROPRIETARY);
    REQUIRE(h.sap == 1);
    REQUIRE(h.mfid == 0x10);
    REQUIRE(memcmp(h.mfData, data, sizeof(data)) == 0);
    REQUIRE(h.dstId == 0);
    requireRoundTrip(P_HEAD);
}

TEST_CASE("DMR response header", "[dmr][data]")
{
    struct dmrDataHeader h;

    REQUIRE(dmrDataHeader_parse(C_RHEAD, &h) == 0);
    REQUIRE(h.format == DMR_DPF_RESPONSE);
    REQUIRE(h.sap == DMR_SAP_IP);
    REQUIRE(h.dstId == UNIT_B);
    REQUIRE(h.srcId == UNIT_A);
    REQUIRE(h.blocks == 0);
    REQUIRE(h.respClass == DMR_RESPONSE_ACK);
    REQUIRE(h.respType == DMR_ACK_TYPE);
    REQUIRE(h.respStatus == 3);
    requireRoundTrip(C_RHEAD);
}

TEST_CASE("DMR unconfirmed data header", "[dmr][data]")
{
    struct dmrDataHeader h;

    REQUIRE(dmrDataHeader_parse(U_HEAD, &h) == 0);
    REQUIRE(h.format == DMR_DPF_UNCONFIRMED);
    REQUIRE(h.sap == DMR_SAP_IP);
    REQUIRE(h.group == 1);
    REQUIRE(h.response == 0);
    REQUIRE(h.padOctets == 17);
    REQUIRE(h.dstId == GROUP);
    REQUIRE(h.blocks == 5);
    REQUIRE(h.fsn == 0);
    REQUIRE(h.sendSeq == 0);
    REQUIRE_FALSE(dmrDataHeader_confirmedBlocks(&h));
    requireRoundTrip(U_HEAD);
}

TEST_CASE("DMR short data headers", "[dmr][data]")
{
    struct dmrDataHeader h;

    SECTION("Defined data")
    {
        REQUIRE(dmrDataHeader_parse(DD_HEAD, &h) == 0);
        REQUIRE(h.format == DMR_DPF_DEFINED);
        REQUIRE(h.sap == DMR_SAP_SHORT_DATA);
        REQUIRE(h.blocks == 2);
        REQUIRE(h.ddFormat == DMR_DD_UTF16BE);
        REQUIRE(h.sarq == 0);
        REQUIRE(h.fullMessage == 1);
        REQUIRE(h.bitPadding == 32);
        REQUIRE_FALSE(dmrDataHeader_confirmedBlocks(&h));
        requireRoundTrip(DD_HEAD);
    }

    SECTION("Status/precoded")
    {
        REQUIRE(dmrDataHeader_parse(SP_HEAD, &h) == 0);
        REQUIRE(h.format == DMR_DPF_RAW);
        REQUIRE(h.blocks == 0);
        REQUIRE(h.response == 1);
        REQUIRE(h.srcPort == 1);
        REQUIRE(h.dstPort == 2);
        REQUIRE(h.status == 0x2A5);
        requireRoundTrip(SP_HEAD);
    }

    SECTION("Raw data")
    {
        uint8_t octets[DMR_DATA_HEADER_LENGTH];
        struct dmrDataHeader raw = {};

        raw.format = DMR_DPF_RAW;
        raw.sap = DMR_SAP_SHORT_DATA;
        raw.dstId = UNIT_A;
        raw.srcId = UNIT_B;
        raw.blocks = 40;
        raw.srcPort = 5;
        raw.dstPort = 6;
        raw.response = 1;
        raw.sarq = 1;
        raw.fullMessage = 1;
        raw.bitPadding = 16;

        REQUIRE(dmrDataHeader_build(&raw, octets) == 0);
        REQUIRE(dmrDataHeader_parse(octets, &h) == 0);
        REQUIRE(h.blocks == 40);
        REQUIRE(h.srcPort == 5);
        REQUIRE(h.dstPort == 6);
        REQUIRE(h.sarq == 1);
        REQUIRE(h.fullMessage == 1);
        REQUIRE(h.bitPadding == 16);
        REQUIRE(dmrDataHeader_confirmedBlocks(&h));
    }
}

TEST_CASE("DMR data header CRC failures", "[dmr][data]")
{
    struct dmrDataHeader h;
    struct dmrDataHeader before;
    uint8_t octets[DMR_DATA_HEADER_LENGTH];

    memset(&before, 0x5A, sizeof(before));
    for (size_t bit = 0; bit < DMR_DATA_HEADER_LENGTH * 8; bit++) {
        memcpy(octets, C_HEAD, sizeof(octets));
        octets[bit / 8] ^= 0x80 >> (bit % 8);
        h = before;
        REQUIRE(dmrDataHeader_parse(octets, &h) == -EBADMSG);
        REQUIRE(memcmp(&h, &before, sizeof(h)) == 0);
    }

    SECTION("A CSBK mask is not a data header mask")
    {
        memcpy(octets, C_HEAD, sizeof(octets));
        octets[10] ^= 0xCC ^ 0xA5;
        octets[11] ^= 0xCC ^ 0xA5;
        REQUIRE(dmrDataHeader_parse(octets, &h) == -EBADMSG);
    }
}

TEST_CASE("DMR unified data transport is not supported", "[dmr][data]")
{
    struct dmrDataHeader udt = {};
    struct dmrDataHeader parsed;
    uint8_t octets[DMR_DATA_HEADER_LENGTH];

    udt.format = DMR_DPF_UDT;
    REQUIRE(dmrDataHeader_build(&udt, octets) == -ENOTSUP);

    /* A UDT header with a good CRC: inverted CRC-CCITT, masked 0xCCCC. */
    memcpy(octets, U_HEAD, sizeof(octets));
    octets[0] &= 0xF0;
    uint16_t crc = crc_ccitt(octets, 10) ^ 0xFFFF ^ 0xCCCC;
    octets[10] = crc >> 8;
    octets[11] = crc & 0xFF;
    REQUIRE(dmrDataHeader_parse(octets, &parsed) == -ENOTSUP);
}
