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
#include <vector>

#include "protocols/DMR/DataControl.h"

static constexpr uint32_t OWN_ID = 3110001;
static constexpr uint32_t PEER_ID = 3110002;
static constexpr uint32_t TALKGROUP = 91;
static constexpr long long START = 1000;

/*
 * A Motorola ARS registration behind an MNIS header, from the vectors of
 * DMR_mnis.cpp: confirmed, one rate 3/4 block, sent to a gateway.
 */
static constexpr uint32_t GATEWAY = 10000;
static const uint8_t ARS_MF[DMR_DATA_MF_LENGTH] = {
    0x02, 0x01, 0x33, 0x12, 0x34, 0x00, 0x09, 0xF0,
};
static const uint8_t ARS_BLOCK[DMR_BLOCK_3_4_LENGTH] = {
    0x00, 0x95, 0x20, 0x04, 0x31, 0x30, 0x30, 0x31, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x17, 0x48, 0x76, 0xFF,
};

static struct dmrDataPacket packet;
static uint8_t work[DMR_DATA_MAX_OCTETS + DMR_MNIS_LEAD_LENGTH];
static uint8_t scratch[DMR_DATA_TX_SCRATCH];

static size_t burstLength(const uint8_t dataType)
{
    switch (dataType) {
        case DMR_DATA_RATE_3_4:
            return DMR_BLOCK_3_4_LENGTH;
        case DMR_DATA_CSBK:
            return DMR_CSBK_LENGTH;
        default:
            return DMR_BLOCK_1_2_LENGTH;
    }
}

/* A burst as the baseband hands it over, from one as it is sent. */
static struct dmrBurst received(const struct dmrDataBurst &sent)
{
    struct dmrBurst b = {};

    b.kind = DMR_BURST_DATA;
    b.dataType = (enum dmrDataType)sent.dataType;
    b.length = burstLength(sent.dataType);
    memcpy(b.data, sent.octets, b.length);
    b.crcOk = true;
    b.locked = true;
    b.slot = 1;

    return b;
}

static std::vector<struct dmrDataBurst> textBursts(const struct dmrTextSend &m,
                                                   const uint8_t preambles = 0)
{
    std::vector<struct dmrDataBurst> bursts(DMR_DATA_TX_MAX_BURSTS);
    int n = dmrData_buildText(&m, preambles, scratch, bursts.data(),
                              bursts.size());
    REQUIRE(n > 0);
    bursts.resize(n);

    return bursts;
}

static struct dmrTextSend message(const char *text, const uint8_t format,
                                  const bool confirmed, const bool group)
{
    struct dmrTextSend m = {};

    m.text = text;
    m.srcId = PEER_ID;
    m.dstId = group ? TALKGROUP : OWN_ID;
    m.format = format;
    m.rate = confirmed ? DMR_RATE_3_4 : DMR_RATE_1_2;
    m.sendSeq = 5;
    m.tmsSeq = 3;
    m.group = group;
    m.confirmed = confirmed;

    return m;
}

static struct dmrRxFilter filter(const uint32_t ownId = OWN_ID)
{
    struct dmrRxFilter f = {};

    f.ownId = ownId;
    f.talkgroup = TALKGROUP;

    return f;
}

/*
 * Feed bursts a slot pair apart from a time, skipping those listed, and
 * return the last end other than none.
 */
static enum dmrDataRxEnd feed(struct dmrDataRx *rx,
                              const std::vector<struct dmrDataBurst> &bursts,
                              long long *now,
                              const struct dmrRxFilter &f = filter(),
                              const std::vector<size_t> &skip = {})
{
    enum dmrDataRxEnd end = DMR_DATA_RX_NONE;

    for (size_t i = 0; i < bursts.size(); i++) {
        bool skipped = false;
        for (size_t s : skip)
            skipped = skipped || (s == i);

        if (skipped == false) {
            struct dmrBurst b = received(bursts[i]);
            enum dmrDataRxEnd e = dmrDataRx_take(rx, &b, &f, *now);
            if (e != DMR_DATA_RX_NONE)
                end = e;
        }

        *now += DMR_DATA_BURST_PERIOD;
    }

    return end;
}

static std::string readText(struct dmrDataRx *rx, struct dmrDataItem *item,
                            int *ret = nullptr)
{
    char text[300];
    int r = dmrDataRx_read(rx, item, text, sizeof(text));
    if (ret != nullptr)
        *ret = r;

    return std::string(text);
}

/* Read a response built by a receiver, as the sender of the packet would. */
static enum dmrDataRxEnd answer(struct dmrDataRx *rx, const uint32_t ownId,
                                struct dmrDataResponse *response)
{
    static struct dmrDataPacket senderPacket;
    static uint8_t senderWork[64];
    struct dmrDataRx sender;
    struct dmrDataBurst bursts[2];
    struct dmrRxFilter f = filter(PEER_ID);
    long long now = START;

    int n = dmrDataRx_buildResponse(rx, ownId, bursts);
    REQUIRE(n > 0);

    dmrDataRx_init(&sender, &senderPacket, senderWork, sizeof(senderWork));
    std::vector<struct dmrDataBurst> v(bursts, bursts + n);
    enum dmrDataRxEnd end = feed(&sender, v, &now, f);
    *response = *dmrDataRx_response(&sender);

    return end;
}

TEST_CASE("DMR data reception of text", "[dmr][data]")
{
    struct dmrDataRx rx;
    struct dmrDataItem item;
    long long now = START;
    int ret;

    dmrDataRx_init(&rx, &packet, work, sizeof(work));

    SECTION("ETSI to a group, unconfirmed, with preambles")
    {
        auto bursts =
            textBursts(message("Hello group", DMR_TEXT_ETSI, false, true),
                       DMR_DATA_PREAMBLES);
        REQUIRE(bursts[0].dataType == DMR_DATA_CSBK);
        REQUIRE(bursts[DMR_DATA_PREAMBLES].dataType == DMR_DATA_HEADER);

        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_PACKET);
        REQUIRE(readText(&rx, &item, &ret) == "Hello group");
        REQUIRE(ret == 0);
        REQUIRE(item.content == DMR_CONTENT_TEXT);
        REQUIRE(item.format == DMR_TEXT_ETSI);
        REQUIRE(item.srcId == PEER_ID);
        REQUIRE(item.dstId == TALKGROUP);
        REQUIRE(item.group == 1);
        REQUIRE(item.confirmed == 0);

        dmrDataRx_delivered(&rx);
        REQUIRE_FALSE(dmrDataRx_responseOwed(&rx));
    }

    SECTION("TMS to this radio, confirmed rate 3/4")
    {
        auto bursts =
            textBursts(message("Hi there", DMR_TEXT_TMS, true, false));

        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_PACKET);
        REQUIRE(readText(&rx, &item) == "Hi there");
        REQUIRE(item.format == DMR_TEXT_TMS);
        REQUIRE(item.confirmed == 1);
        REQUIRE(item.tmsAck == 0);

        /* Acknowledged only once delivered. */
        REQUIRE_FALSE(dmrDataRx_responseOwed(&rx));
        dmrDataRx_delivered(&rx);
        REQUIRE(dmrDataRx_responseOwed(&rx));

        struct dmrDataResponse r;
        REQUIRE(answer(&rx, OWN_ID, &r) == DMR_DATA_RX_RESPONSE);
        REQUIRE(r.respClass == DMR_RESPONSE_ACK);
        REQUIRE(r.sendSeq == 5);
        REQUIRE(r.srcId == OWN_ID);
        REQUIRE_FALSE(dmrDataRx_responseOwed(&rx));
    }

    SECTION("Defined short data, ISO 8859-1")
    {
        auto bursts =
            textBursts(message("Grüße", DMR_TEXT_DEFINED, false, false));

        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_PACKET);
        REQUIRE(readText(&rx, &item) == "Grüße");
        REQUIRE(item.format == DMR_TEXT_DEFINED);
    }

    SECTION("A header that came before the baseband locked")
    {
        auto bursts = textBursts(message("early", DMR_TEXT_ETSI, false, true));
        struct dmrRxFilter f = filter();

        struct dmrBurst h = received(bursts[0]);
        h.locked = false;
        REQUIRE(dmrDataRx_take(&rx, &h, &f, now) == DMR_DATA_RX_NONE);
        now += DMR_DATA_BURST_PERIOD;
        bursts.erase(bursts.begin());
        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_PACKET);
        REQUIRE(readText(&rx, &item) == "early");
    }

    SECTION("A header that failed its check is not taken")
    {
        auto bursts = textBursts(message("bad", DMR_TEXT_ETSI, false, true));
        bursts[0].octets[4] ^= 0x01;
        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_NONE);
    }
}

TEST_CASE("DMR data reception by address", "[dmr][data]")
{
    struct dmrDataRx rx;
    long long now = START;

    dmrDataRx_init(&rx, &packet, work, sizeof(work));

    SECTION("Another group")
    {
        auto m = message("x", DMR_TEXT_ETSI, false, true);
        m.dstId = TALKGROUP + 1;
        REQUIRE(feed(&rx, textBursts(m), &now) == DMR_DATA_RX_NONE);
    }

    SECTION("Another station")
    {
        auto m = message("x", DMR_TEXT_ETSI, true, false);
        m.dstId = OWN_ID + 1;
        REQUIRE(feed(&rx, textBursts(m), &now) == DMR_DATA_RX_NONE);
    }

    SECTION("Promiscuous takes it, but owes no response")
    {
        auto m = message("x", DMR_TEXT_ETSI, true, false);
        struct dmrRxFilter f = filter();
        m.dstId = OWN_ID + 1;
        f.promiscuous = true;

        REQUIRE(feed(&rx, textBursts(m), &now, f) == DMR_DATA_RX_PACKET);
        dmrDataRx_delivered(&rx);
        REQUIRE(dmrDataRx_responseOwed(&rx) == false);
    }

    SECTION("Confirmed data to a group owes no response")
    {
        auto m = message("x", DMR_TEXT_ETSI, true, true);
        REQUIRE(feed(&rx, textBursts(m), &now) == DMR_DATA_RX_PACKET);
        dmrDataRx_delivered(&rx);
        REQUIRE(dmrDataRx_responseOwed(&rx) == false);
    }
}

TEST_CASE("DMR data reception of lost blocks", "[dmr][data]")
{
    static const char LONG_TEXT[] = "A text long enough for several blocks";
    struct dmrDataRx rx;
    struct dmrDataItem item;
    long long now = START;

    dmrDataRx_init(&rx, &packet, work, sizeof(work));

    SECTION("An unconfirmed block lost in the middle")
    {
        auto bursts =
            textBursts(message(LONG_TEXT, DMR_TEXT_ETSI, false, true));
        REQUIRE(bursts.size() > 4);

        REQUIRE(feed(&rx, bursts, &now, filter(), { 2 }) == DMR_DATA_RX_BROKEN);
        REQUIRE(packet.count == bursts.size() - 2);
        REQUIRE_FALSE(dmrDataRx_responseOwed(&rx));
    }

    SECTION("An unconfirmed block that failed the baseband's check")
    {
        auto bursts =
            textBursts(message(LONG_TEXT, DMR_TEXT_ETSI, false, true));
        struct dmrRxFilter f = filter();
        enum dmrDataRxEnd end = DMR_DATA_RX_NONE;

        for (size_t i = 0; i < bursts.size(); i++) {
            struct dmrBurst b = received(bursts[i]);
            b.crcOk = (i != 1);
            end = dmrDataRx_take(&rx, &b, &f, now);
            now += DMR_DATA_BURST_PERIOD;
        }

        REQUIRE(end == DMR_DATA_RX_BROKEN);
    }

    SECTION("The last unconfirmed block lost ends the packet late")
    {
        auto bursts =
            textBursts(message(LONG_TEXT, DMR_TEXT_ETSI, false, true));
        bursts.pop_back();

        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_NONE);
        long long last = now - DMR_DATA_BURST_PERIOD;
        REQUIRE(dmrDataRx_expire(&rx, last + DMR_DATA_RX_TIMEOUT - 1)
                == DMR_DATA_RX_NONE);
        REQUIRE(dmrDataRx_expire(&rx, last + DMR_DATA_RX_TIMEOUT)
                == DMR_DATA_RX_BROKEN);
        REQUIRE(dmrDataRx_expire(&rx, last + 1000) == DMR_DATA_RX_NONE);
    }

    SECTION("A confirmed block lost is asked for and comes again")
    {
        auto m = message(LONG_TEXT, DMR_TEXT_ETSI, true, false);
        auto bursts = textBursts(m);
        REQUIRE(bursts.size() > 3);

        REQUIRE(feed(&rx, bursts, &now, filter(), { 2 }) == DMR_DATA_RX_BROKEN);
        REQUIRE(dmrDataRx_responseOwed(&rx));

        struct dmrDataBurst response[2];
        REQUIRE(dmrDataRx_buildResponse(&rx, OWN_ID, response) == 2);
        REQUIRE(response[1].dataType == DMR_DATA_RATE_HALF);

        /* The selective retry: C_HEAD with F clear, then the block. */
        struct dmrDataHeader h;
        REQUIRE(dmrDataHeader_parse(bursts[0].octets, &h) == 0);
        h.fullMessage = 0;
        h.blocks = 1;
        h.padOctets = 0;
        std::vector<struct dmrDataBurst> retry(2);
        retry[0].dataType = DMR_DATA_HEADER;
        dmrDataHeader_build(&h, retry[0].octets);
        retry[1] = bursts[2];

        now += 500;
        REQUIRE(feed(&rx, retry, &now) == DMR_DATA_RX_PACKET);
        REQUIRE(readText(&rx, &item) == LONG_TEXT);
    }

    SECTION("A confirmed packet whose blocks stop is answered at expiry")
    {
        auto bursts =
            textBursts(message(LONG_TEXT, DMR_TEXT_ETSI, true, false));
        bursts.pop_back();

        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_NONE);
        REQUIRE(dmrDataRx_expire(&rx, now + DMR_DATA_RX_TIMEOUT)
                == DMR_DATA_RX_BROKEN);
        REQUIRE(dmrDataRx_responseOwed(&rx));

        struct dmrDataResponse r;
        REQUIRE(answer(&rx, OWN_ID, &r) == DMR_DATA_RX_RESPONSE);
        REQUIRE(r.respClass == DMR_RESPONSE_SACK);
    }

    SECTION("A whole confirmed packet sent again starts over")
    {
        auto bursts =
            textBursts(message(LONG_TEXT, DMR_TEXT_ETSI, true, false));
        REQUIRE(feed(&rx, bursts, &now, filter(), { 1 }) == DMR_DATA_RX_BROKEN);

        now += 500;
        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_PACKET);
        REQUIRE(readText(&rx, &item) == LONG_TEXT);
    }
}

TEST_CASE("DMR data reception of repeats", "[dmr][data]")
{
    struct dmrDataRx rx;
    long long now = START;
    struct dmrDataResponse r;

    dmrDataRx_init(&rx, &packet, work, sizeof(work));
    auto bursts = textBursts(message("once", DMR_TEXT_ETSI, true, false));

    REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_PACKET);
    dmrDataRx_delivered(&rx);
    REQUIRE(answer(&rx, OWN_ID, &r) == DMR_DATA_RX_RESPONSE);

    SECTION("The same N(S) again is acknowledged, not delivered")
    {
        now += 1000;
        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_REPEAT);
        REQUIRE(dmrDataRx_responseOwed(&rx));
        REQUIRE(answer(&rx, OWN_ID, &r) == DMR_DATA_RX_RESPONSE);
        REQUIRE(r.respClass == DMR_RESPONSE_ACK);
    }

    SECTION("The next N(S) is new")
    {
        auto m = message("twice", DMR_TEXT_ETSI, true, false);
        m.sendSeq = 6;
        REQUIRE(feed(&rx, textBursts(m), &now) == DMR_DATA_RX_PACKET);
    }

    SECTION("A resynchronising header forgets the last N(S)")
    {
        struct dmrDataHeader h;
        REQUIRE(dmrDataHeader_parse(bursts[0].octets, &h) == 0);
        h.resync = 1;
        dmrDataHeader_build(&h, bursts[0].octets);
        REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_PACKET);
    }

    SECTION("Unconfirmed data has no repeats")
    {
        auto m = message("once", DMR_TEXT_ETSI, false, false);
        auto u = textBursts(m);
        REQUIRE(feed(&rx, u, &now) == DMR_DATA_RX_PACKET);
        dmrDataRx_delivered(&rx);
        REQUIRE(feed(&rx, u, &now) == DMR_DATA_RX_PACKET);
    }
}

TEST_CASE("DMR data reception behind an MNIS header", "[dmr][data]")
{
    struct dmrDataRx rx;
    struct dmrDataItem item;
    struct dmrDataResponse r;
    long long now = START;
    int ret;

    dmrDataRx_init(&rx, &packet, work, sizeof(work));

    struct dmrDataHeader h = {};
    h.format = DMR_DPF_CONFIRMED;
    h.sap = DMR_SAP_PROPRIETARY;
    h.srcId = PEER_ID;
    h.dstId = GATEWAY;
    h.blocks = 2;
    h.padOctets = 4;
    h.fullMessage = 1;
    h.response = 1;

    struct dmrDataHeader ph = {};
    ph.format = DMR_DPF_PROPRIETARY;
    ph.sap = DMR_MNIS_SAP;
    ph.mfid = DMR_MNIS_MFID;
    memcpy(ph.mfData, ARS_MF, sizeof(ARS_MF));

    std::vector<struct dmrDataBurst> bursts(3);
    bursts[0].dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(&h, bursts[0].octets);
    bursts[1].dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(&ph, bursts[1].octets);
    bursts[2].dataType = DMR_DATA_RATE_3_4;
    memcpy(bursts[2].octets, ARS_BLOCK, sizeof(ARS_BLOCK));

    /* Its CRC is the MNIS one: the generic check would refuse it. */
    REQUIRE(feed(&rx, bursts, &now, filter(GATEWAY)) == DMR_DATA_RX_PACKET);
    readText(&rx, &item, &ret);
    REQUIRE(ret == -ENOTSUP);

    dmrDataRx_delivered(&rx);
    REQUIRE(answer(&rx, GATEWAY, &r) == DMR_DATA_RX_RESPONSE);
    REQUIRE(r.respClass == DMR_RESPONSE_ACK);
}

TEST_CASE("DMR data reception of a position", "[dmr][data]")
{
    struct dmrDataRx rx;
    struct dmrDataItem item;
    long long now = START;
    int ret;

    dmrDataRx_init(&rx, &packet, work, sizeof(work));

    struct dmrLocation loc = {};
    loc.latitude = 45123456;
    loc.longitude = -93654321;
    loc.speed = DMR_LOCATION_UNKNOWN;
    loc.heading = DMR_LOCATION_UNKNOWN;
    loc.hasPosition = 1;

    uint8_t lrrp[64];
    int n = dmrLrrp_buildResponse(&loc, lrrp, sizeof(lrrp));
    REQUIRE(n > 0);

    struct dmrUdpDatagram dg = {};
    dg.payload = lrrp;
    dg.length = n;
    dg.srcIp = dmrIp_address(PEER_ID, false);
    dg.dstIp = dmrIp_address(OWN_ID, false);
    dg.srcPort = DMR_PORT_LRRP;
    dg.dstPort = DMR_PORT_LRRP;

    uint8_t ip[128];
    int length = dmrUdp_build(&dg, ip, sizeof(ip));
    REQUIRE(length > 0);

    struct dmrDataHeader h = {};
    h.format = DMR_DPF_UNCONFIRMED;
    h.sap = DMR_SAP_IP;
    h.srcId = PEER_ID;
    h.dstId = OWN_ID;
    h.fullMessage = 1;

    uint8_t blocks[256];
    int count = dmrData_buildBlocks(&h, DMR_RATE_1_2, ip, length, blocks,
                                    sizeof(blocks));
    REQUIRE(count > 0);

    std::vector<struct dmrDataBurst> bursts(1 + count);
    bursts[0].dataType = DMR_DATA_HEADER;
    dmrDataHeader_build(&h, bursts[0].octets);
    for (int i = 0; i < count; i++) {
        bursts[1 + i].dataType = DMR_DATA_RATE_HALF;
        memcpy(bursts[1 + i].octets, &blocks[i * DMR_BLOCK_1_2_LENGTH],
               DMR_BLOCK_1_2_LENGTH);
    }

    REQUIRE(feed(&rx, bursts, &now) == DMR_DATA_RX_PACKET);
    readText(&rx, &item, &ret);
    REQUIRE(ret == 0);
    REQUIRE(item.content == DMR_CONTENT_LOCATION);
    REQUIRE(item.location.latitude == loc.latitude);
    REQUIRE(item.location.longitude == loc.longitude);
}

TEST_CASE("DMR data bursts of a text to send", "[dmr][data]")
{
    struct dmrDataBurst bursts[DMR_DATA_TX_MAX_BURSTS];

    SECTION("Preambles count down to the header")
    {
        auto m = message("Hi", DMR_TEXT_ETSI, false, true);
        int n = dmrData_buildText(&m, 3, scratch, bursts, 49);
        REQUIRE(n > 3 + 1);

        for (int i = 0; i < 3; i++) {
            struct dmrCsbk csbk;
            struct dmrPreCsbk pre;
            REQUIRE(bursts[i].dataType == DMR_DATA_CSBK);
            dmrCsbk_parse(bursts[i].octets, &csbk);
            REQUIRE(dmrCsbk_parsePreCsbk(&csbk, &pre) == 0);
            REQUIRE(pre.blocksToFollow == n - 1 - i);
            REQUIRE(pre.dstId == TALKGROUP);
            REQUIRE(pre.groupTarget);
            REQUIRE(pre.dataFollows);
        }

        REQUIRE(bursts[3].dataType == DMR_DATA_HEADER);
        REQUIRE(bursts[4].dataType == DMR_DATA_RATE_HALF);
    }

    SECTION("Rate 3/4 blocks")
    {
        auto m = message("Hi", DMR_TEXT_TMS, true, false);
        int n = dmrData_buildText(&m, 0, scratch, bursts, 49);
        REQUIRE(n > 1);
        REQUIRE(bursts[1].dataType == DMR_DATA_RATE_3_4);
    }

    SECTION("The longest text fits")
    {
        std::string text(DMR_TEXT_MAX_UNITS, 'x');
        auto m = message(text.c_str(), DMR_TEXT_TMS, true, false);
        m.rate = DMR_RATE_1_2;
        int n = dmrData_buildText(&m, DMR_DATA_PREAMBLES, scratch, bursts,
                                  DMR_DATA_TX_MAX_BURSTS);
        REQUIRE(n > 0);
        REQUIRE(n <= DMR_DATA_TX_MAX_BURSTS);
    }

    SECTION("Refusals")
    {
        auto m = message("Hi", DMR_TEXT_ETSI, false, true);
        REQUIRE(dmrData_buildText(&m, 0, scratch, bursts, 3) == -EMSGSIZE);
        m.rate = DMR_RATE_1;
        REQUIRE(dmrData_buildText(&m, 0, scratch, bursts, 49) == -ENOTSUP);
        m.rate = DMR_RATE_1_2;
        m.format = 7;
        REQUIRE(dmrData_buildText(&m, 0, scratch, bursts, 49) == -ENOTSUP);
    }

    SECTION("A TMS acknowledgement")
    {
        struct dmrDataRx rx;
        struct dmrDataItem item;
        long long now = START;
        int ret;

        auto m = message(nullptr, DMR_TEXT_TMS, true, false);
        m.tmsSeq = 10;
        int n = dmrData_buildTmsAck(&m, 0, scratch, bursts, 49);
        REQUIRE(n > 1);

        dmrDataRx_init(&rx, &packet, work, sizeof(work));
        std::vector<struct dmrDataBurst> v(bursts, bursts + n);
        REQUIRE(feed(&rx, v, &now) == DMR_DATA_RX_PACKET);
        readText(&rx, &item, &ret);
        REQUIRE(ret == -ENOMSG);
    }
}

TEST_CASE("DMR data sending", "[dmr][data]")
{
    struct dmrDataTx tx;
    long long now = START;

    SECTION("Unconfirmed: sent once the channel is idle")
    {
        dmrDataTx_start(&tx, false, TALKGROUP, 0, now, 1);
        REQUIRE(dmrDataTx_step(&tx, true, now) == DMR_DATA_TX_SEND);
        REQUIRE(dmrDataTx_step(&tx, true, now) == DMR_DATA_TX_WAIT);
        dmrDataTx_sent(&tx, now + 500);
        REQUIRE(tx.active == 0);
    }

    struct dmrDataResponse ack = {};
    ack.srcId = OWN_ID;
    ack.respClass = DMR_RESPONSE_ACK;
    ack.sendSeq = 5;

    dmrDataTx_start(&tx, true, OWN_ID, 5, now, 1);
    REQUIRE(dmrDataTx_step(&tx, true, now) == DMR_DATA_TX_SEND);
    dmrDataTx_sent(&tx, now);

    SECTION("Acknowledged")
    {
        REQUIRE(dmrDataTx_step(&tx, true, now + 100) == DMR_DATA_TX_WAIT);
        dmrDataTx_response(&tx, &ack);
        REQUIRE(dmrDataTx_step(&tx, true, now + 200) == DMR_DATA_TX_DONE);
        REQUIRE(tx.tries == 1);
    }

    SECTION("A response from another station or for another N(S)")
    {
        struct dmrDataResponse other = ack;
        other.srcId = PEER_ID;
        dmrDataTx_response(&tx, &other);
        other = ack;
        other.sendSeq = 6;
        dmrDataTx_response(&tx, &other);
        REQUIRE(dmrDataTx_step(&tx, true, now + 100) == DMR_DATA_TX_WAIT);
    }

    SECTION("No response: tried again, then given up")
    {
        for (int i = 1; i < DMR_DATA_TX_TRIES; i++) {
            now += DMR_DATA_RESPONSE_WAIT;
            REQUIRE(dmrDataTx_step(&tx, true, now) == DMR_DATA_TX_WAIT);
            enum dmrDataTxStep step = DMR_DATA_TX_WAIT;
            for (int t = 0; (t < 1000) && (step == DMR_DATA_TX_WAIT); t++) {
                now += 10;
                step = dmrDataTx_step(&tx, true, now);
            }
            REQUIRE(step == DMR_DATA_TX_SEND);
            dmrDataTx_sent(&tx, now);
        }

        REQUIRE(tx.tries == DMR_DATA_TX_TRIES);
        now += DMR_DATA_RESPONSE_WAIT;
        REQUIRE(dmrDataTx_step(&tx, true, now) == DMR_DATA_TX_FAILED);
        REQUIRE(tx.error == -ETIMEDOUT);
        REQUIRE(tx.active == 0);
    }

    SECTION("A selective acknowledgement is answered with the packet again")
    {
        struct dmrDataResponse sack = ack;
        sack.respClass = DMR_RESPONSE_SACK;
        dmrDataTx_response(&tx, &sack);
        REQUIRE(dmrDataTx_step(&tx, true, now + 100) == DMR_DATA_TX_WAIT);
        REQUIRE(tx.active == 1);
        REQUIRE(tx.waiting == 0);
    }

    SECTION("A refusal ends it")
    {
        struct dmrDataResponse nack = ack;
        nack.respClass = DMR_RESPONSE_NACK;
        nack.respType = DMR_NACK_MEMORY_FULL;
        dmrDataTx_response(&tx, &nack);
        REQUIRE(dmrDataTx_step(&tx, true, now + 100) == DMR_DATA_TX_FAILED);
        REQUIRE(tx.error == -ECONNREFUSED);
    }

    SECTION("A busy channel until T_DataTxLmt")
    {
        dmrDataTx_start(&tx, true, OWN_ID, 5, now, 1);
        enum dmrDataTxStep step = DMR_DATA_TX_WAIT;
        while (step == DMR_DATA_TX_WAIT) {
            now += 100;
            step = dmrDataTx_step(&tx, false, now);
        }

        REQUIRE(step == DMR_DATA_TX_FAILED);
        REQUIRE(tx.error == -ETIMEDOUT);
        REQUIRE(now >= START + DMR_DATA_TX_LIMIT);
    }
}
