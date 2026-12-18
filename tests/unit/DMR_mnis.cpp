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
#include "protocols/DMR/IpDatagram.h"
#include "protocols/DMR/Mnis.h"

/*
 * Synthetic packets laid out as the Motorola ones seen off the air, built by
 * a separate Python script: the message CRC over manufacturer data octets 1
 * to 7, then the data and pad, last octet left out. Addresses, packet
 * numbers and payloads are made up.
 */
static constexpr uint32_t RADIO = 1001;
static constexpr uint32_t GATEWAY = 10000;

/*
 * An ARS device registration from RADIO, confirmed, one rate 3/4 block:
 * length 9, header 0xF0 (extended, acknowledge, priority, control, device
 * registration), extension 0x20 (initial event), the device "1001", no user
 * and no password. The header carries "00 09 F0", the block the rest.
 */
static const uint8_t ARS_MF[DMR_DATA_MF_LENGTH] = {
    0x02, 0x01, 0x33, 0x12, 0x34, 0x00, 0x09, 0xF0,
};

static const uint8_t ARS_BLOCK[DMR_BLOCK_3_4_LENGTH] = {
    0x00, 0x95, 0x20, 0x04, 0x31, 0x30, 0x30, 0x31, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x48, 0x76, 0xFF,
};

static const uint8_t ARS_PAYLOAD[] = {
    0x00, 0x09, 0xF0, 0x20, 0x04, 0x31, 0x30, 0x30, 0x31, 0x00, 0x00,
};

static constexpr uint8_t ARS_PAD = 4;

/* An LRRP-numbered packet, unconfirmed, two rate 1/2 blocks of counting. */
static const uint8_t LRRP_MF[DMR_DATA_MF_LENGTH] = {
    0x02, 0x01, 0x11, 0xBE, 0xEF, 0x0D, 0x14, 0x22,
};

static const uint8_t LRRP_BLOCKS[2][DMR_BLOCK_1_2_LENGTH] = {
    { 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C, 0x2D, 0x2E },
    { 0x2F, 0x30, 0x31, 0x32, 0x33, 0x00, 0x00, 0x00, 0x5C, 0x5D, 0x57, 0x14 },
};

static constexpr uint8_t LRRP_PAD = 3;
static constexpr size_t LRRP_LENGTH = 20;

static constexpr size_t BUFFER_SIZE = 64;

static struct dmrDataHeader dataHeader(const uint8_t format, const uint8_t pad,
                                       const uint8_t blocks)
{
    struct dmrDataHeader h = {};

    h.format = format;
    h.sap = DMR_SAP_PROPRIETARY;
    h.srcId = RADIO;
    h.dstId = GATEWAY;
    h.blocks = blocks;
    h.padOctets = pad;
    h.fullMessage = 1;
    h.response = (format == DMR_DPF_CONFIRMED) ? 1 : 0;

    return h;
}

static struct dmrDataHeader mnisHeader(const uint8_t *mf)
{
    struct dmrDataHeader h = {};

    h.format = DMR_DPF_PROPRIETARY;
    h.sap = DMR_MNIS_SAP;
    h.mfid = DMR_MNIS_MFID;
    memcpy(h.mfData, mf, DMR_DATA_MF_LENGTH);

    return h;
}

static void startArs(struct dmrDataPacket *p, const uint8_t *mf)
{
    struct dmrDataHeader h = dataHeader(DMR_DPF_CONFIRMED, ARS_PAD, 2);
    struct dmrDataHeader ph = mnisHeader(mf);

    REQUIRE(dmrDataPacket_start(p, &h) == 0);
    REQUIRE(dmrDataPacket_addHeader(p, &ph) == 0);
}

TEST_CASE("DMR MNIS header", "[dmr][data]")
{
    struct dmrDataHeader h = mnisHeader(ARS_MF);
    uint8_t octets[DMR_DATA_HEADER_LENGTH];
    struct dmrDataHeader read;

    REQUIRE(dmrMnis_isHeader(&h));

    REQUIRE(dmrDataHeader_build(&h, octets) == 0);
    REQUIRE(octets[0] == 0x1F);
    REQUIRE(octets[1] == 0x10);
    REQUIRE(dmrDataHeader_parse(octets, &read) == 0);
    REQUIRE(dmrMnis_isHeader(&read));

    SECTION("The encryption header is not one")
    {
        h.sap = DMR_SAP_IP;
        REQUIRE_FALSE(dmrMnis_isHeader(&h));
    }

    SECTION("Another format octet")
    {
        h.mfData[0] = 0x01;
        REQUIRE_FALSE(dmrMnis_isHeader(&h));
    }

    SECTION("Another manufacturer")
    {
        h.mfid = 0x68;
        REQUIRE_FALSE(dmrMnis_isHeader(&h));
    }
}

TEST_CASE("DMR MNIS confirmed ARS registration", "[dmr][data]")
{
    static struct dmrDataPacket p;
    struct dmrMnisDatagram dg;
    uint8_t buffer[BUFFER_SIZE];

    startArs(&p, ARS_MF);
    REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_3_4, ARS_BLOCK) == 0);
    REQUIRE(dmrMnis_finish(&p, buffer, sizeof(buffer), &dg) == 0);

    REQUIRE(dg.app == DMR_MNIS_ARS);
    REQUIRE(dg.type == 0x01);
    REQUIRE(dg.udp.ident == 0x1234);
    REQUIRE(dg.udp.srcIp == dmrIp_address(RADIO, false));
    REQUIRE(dg.udp.dstIp == dmrIp_address(GATEWAY, false));
    REQUIRE(dg.udp.srcPort == DMR_PORT_ARS);
    REQUIRE(dg.udp.dstPort == DMR_PORT_ARS);
    REQUIRE(dg.udp.length == sizeof(ARS_PAYLOAD));
    REQUIRE(memcmp(dg.udp.payload, ARS_PAYLOAD, sizeof(ARS_PAYLOAD)) == 0);

    SECTION("The standard message CRC does not hold")
    {
        const uint8_t *payload;
        size_t length;

        REQUIRE(dmrDataPacket_finish(&p, &payload, &length) == -EBADMSG);
    }

    SECTION("The CRC covers the packet number")
    {
        uint8_t mf[DMR_DATA_MF_LENGTH];

        memcpy(mf, ARS_MF, sizeof(mf));
        mf[4] ^= 1;
        startArs(&p, mf);
        REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_3_4, ARS_BLOCK) == 0);
        REQUIRE(dmrMnis_finish(&p, buffer, sizeof(buffer), &dg) == -EBADMSG);
    }

    SECTION("Buffer too small")
    {
        size_t need = DMR_MNIS_LEAD_LENGTH + DMR_BLOCK_3_4_LENGTH - 2
                    - DMR_MESSAGE_CRC_LENGTH;

        REQUIRE(dmrMnis_finish(&p, buffer, need - 1, &dg) == -EMSGSIZE);
        REQUIRE(dmrMnis_finish(&p, buffer, need, &dg) == 0);
    }
}

static int finishLrrp(const uint8_t *last, struct dmrMnisDatagram *dg,
                      uint8_t *buffer)
{
    static struct dmrDataPacket p;
    struct dmrDataHeader h = dataHeader(DMR_DPF_UNCONFIRMED, LRRP_PAD, 3);
    struct dmrDataHeader ph = mnisHeader(LRRP_MF);

    REQUIRE(dmrDataPacket_start(&p, &h) == 0);
    REQUIRE(dmrDataPacket_addHeader(&p, &ph) == 0);
    REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, LRRP_BLOCKS[0]) == 0);
    REQUIRE(dmrMnis_finish(&p, buffer, BUFFER_SIZE, dg) == -EAGAIN);
    REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_1_2, last) == 0);

    return dmrMnis_finish(&p, buffer, BUFFER_SIZE, dg);
}

TEST_CASE("DMR MNIS unconfirmed packet", "[dmr][data]")
{
    struct dmrMnisDatagram dg;
    uint8_t buffer[BUFFER_SIZE];
    uint8_t last[DMR_BLOCK_1_2_LENGTH];

    REQUIRE(finishLrrp(LRRP_BLOCKS[1], &dg, buffer) == 0);

    REQUIRE(dg.app == DMR_MNIS_LRRP);
    REQUIRE(dg.udp.ident == 0xBEEF);
    REQUIRE(dg.udp.srcPort == DMR_PORT_LRRP);
    REQUIRE(dg.udp.length == LRRP_LENGTH);
    REQUIRE(dg.udp.payload[0] == 0x0D);
    for (size_t i = 2; i < LRRP_LENGTH; i++)
        REQUIRE(dg.udp.payload[i] == 0x22 + i - 2);

    /* The last pad octet falls outside the last 16-bit word. */
    memcpy(last, LRRP_BLOCKS[1], sizeof(last));
    last[7] = 0xFF;
    REQUIRE(finishLrrp(last, &dg, buffer) == 0);

    last[6] = 0xFF;
    REQUIRE(finishLrrp(last, &dg, buffer) == -EBADMSG);
}

TEST_CASE("DMR MNIS needs its header", "[dmr][data]")
{
    static struct dmrDataPacket p;
    struct dmrDataHeader h = dataHeader(DMR_DPF_CONFIRMED, ARS_PAD, 1);
    struct dmrMnisDatagram dg;
    uint8_t buffer[BUFFER_SIZE];

    REQUIRE(dmrDataPacket_start(&p, &h) == 0);
    REQUIRE(dmrDataPacket_addBlock(&p, DMR_RATE_3_4, ARS_BLOCK) == 0);
    REQUIRE(dmrMnis_finish(&p, buffer, sizeof(buffer), &dg) == -EPROTO);
}
