/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <tetra/tetra.h>
#include <tetra/tetra_sds.h>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// The uplink side of libtetra's receiver, which a base station would run
extern "C" {
#include "tmo_int.h"
}

#include "protocols/TETRA/MobileUplink.hpp"

using TETRA::MobileUplink;

static constexpr uint32_t OUR_ISSI = 1001;
static constexpr uint32_t GROUP = 5000;
static constexpr uint32_t UNIT = 2002;
static constexpr uint16_t CALL_ID = 321;
static constexpr uint16_t STATUS = 32770;
static constexpr uint8_t REFERENCE = 77;
static constexpr uint8_t PDU_LOCATION_UPDATE = 2;
static constexpr uint8_t PDU_GROUP_ATTACH = 7;

// What the base station side made of the blocks
struct heard {
    std::vector<struct tetra_call> calls;
    std::vector<struct tetra_pdu> pdus;
    std::vector<std::string> texts;
    std::vector<struct tetra_sds> sds;
    std::vector<uint8_t> references;
};

static void onEvent(void *user, const struct tetra_event *ev)
{
    struct heard *h = static_cast<struct heard *>(user);

    switch (ev->type) {
        case TETRA_EV_CALL:
            h->calls.push_back(ev->u.call);
            break;
        case TETRA_EV_PDU:
            h->pdus.push_back(ev->u.pdu);
            break;
        case TETRA_EV_SDS: {
            struct tetra_sds_text text;
            char utf8[256];

            h->sds.push_back(ev->u.sds);
            if ((ev->u.sds.type != TETRA_SDS_STATUS)
                && (tetra_sds_parse_text(&ev->u.sds, &text) == 0)
                && (tetra_sds_text_utf8(&text, utf8, sizeof(utf8)) >= 0)) {
                h->texts.push_back(utf8);
                h->references.push_back(text.msg_ref);
            }
            break;
        }
        default:
            break;
    }
}

// Give the blocks of a message to the uplink MAC of the base station side
static std::unique_ptr<struct heard> receive(const MobileUplink &uplink,
                                             const size_t count)
{
    auto h = std::make_unique<struct heard>();
    auto rx = std::make_unique<struct tetra_tmo_rx>();
    struct tetra_rx_config cfg = {};
    cfg.cb = onEvent;
    cfg.user = h.get();
    cfg.promiscuous = true;
    tetra_tmo_init(rx.get(), &cfg);
    rx->in_uplink = true;

    for (size_t i = 0; i < count; i++) {
        const MobileUplink::Block &block = uplink[i];
        uint8_t packed[(MobileUplink::FULL_BITS + 7) / 8] = {};
        for (size_t bit = 0; bit < block.length; bit++)
            packed[bit / 8] |= block.bits[bit] << (7 - (bit % 8));

        const bool half = (block.length == MobileUplink::HALF_BITS);
        tmo_ul_block(rx.get(), half ? TMO_UL_SCH_HU : TMO_UL_SCH_F, packed,
                     block.length);
    }

    return h;
}

TEST_CASE("TETRA mobile's call control messages are read by a base station",
          "[tetra][mobile]")
{
    MobileUplink uplink;
    uplink.init(OUR_ISSI);

    SECTION("U-SETUP of a group call")
    {
        REQUIRE(uplink.setup(GROUP, true) == 1);
        auto h = receive(uplink, 1);
        REQUIRE(h->calls.size() == 1);
        REQUIRE(h->calls[0].what == TETRA_CALL_SETUP);
        REQUIRE(h->calls[0].src_ssi == OUR_ISSI);
        REQUIRE(h->calls[0].dst_ssi == GROUP);
        REQUIRE(h->calls[0].group);
        REQUIRE(!h->calls[0].encrypted);
        REQUIRE(h->calls[0].circuit_type == 0);
    }

    SECTION("U-SETUP of an individual call")
    {
        REQUIRE(uplink.setup(UNIT, false) == 1);
        auto h = receive(uplink, 1);
        REQUIRE(h->calls.size() == 1);
        REQUIRE(h->calls[0].dst_ssi == UNIT);
        REQUIRE(!h->calls[0].group);
    }

    SECTION("U-CONNECT, U-TX DEMAND, U-TX CEASED and U-DISCONNECT")
    {
        REQUIRE(uplink.connect(CALL_ID) == 1);
        auto h = receive(uplink, 1);
        REQUIRE(h->calls.size() == 1);
        REQUIRE(h->calls[0].what == TETRA_CALL_CONNECT);
        REQUIRE(h->calls[0].call_id == CALL_ID);

        REQUIRE(uplink.txDemand(CALL_ID) == 1);
        h = receive(uplink, 1);
        REQUIRE(h->calls.size() == 1);
        REQUIRE(h->calls[0].what == TETRA_CALL_TX_DEMAND);
        REQUIRE(h->calls[0].call_id == CALL_ID);
        REQUIRE(h->calls[0].src_ssi == OUR_ISSI);

        REQUIRE(uplink.txCeased(CALL_ID) == 1);
        h = receive(uplink, 1);
        REQUIRE(h->calls.size() == 1);
        REQUIRE(h->calls[0].what == TETRA_CALL_TX_CEASED);
        REQUIRE(h->calls[0].call_id == CALL_ID);

        REQUIRE(uplink.disconnect(CALL_ID) == 1);
        h = receive(uplink, 1);
        REQUIRE(h->calls.size() == 1);
        REQUIRE(h->calls[0].what == TETRA_CALL_RELEASE);
        REQUIRE(h->calls[0].call_id == CALL_ID);
    }
}

TEST_CASE("TETRA mobile's short data is read by a base station",
          "[tetra][mobile]")
{
    MobileUplink uplink;
    uplink.init(OUR_ISSI);

    SECTION("a status fits the control burst")
    {
        REQUIRE(uplink.status(UNIT, STATUS) == 1);
        auto h = receive(uplink, 1);
        REQUIRE(h->sds.size() == 1);
        REQUIRE(h->sds[0].type == TETRA_SDS_STATUS);
        REQUIRE(h->sds[0].status == STATUS);
        REQUIRE(h->sds[0].src_ssi == OUR_ISSI);
        REQUIRE(h->sds[0].dst_ssi == UNIT);
    }

    SECTION("a short text takes a start and an end")
    {
        static const char TEXT[] = "Hello TETRA";
        REQUIRE(uplink.text(UNIT, TEXT, REFERENCE) == 2);
        REQUIRE(uplink[0].length == MobileUplink::HALF_BITS);
        REQUIRE(uplink[1].length == MobileUplink::FULL_BITS);
        auto h = receive(uplink, 2);
        REQUIRE(h->texts.size() == 1);
        REQUIRE(h->texts[0] == TEXT);
        REQUIRE(h->references[0] == REFERENCE);
        REQUIRE(h->sds[0].src_ssi == OUR_ISSI);
        REQUIRE(h->sds[0].dst_ssi == UNIT);
        REQUIRE(h->sds[0].complete);
    }

    SECTION("a long text takes fragments in between")
    {
        const std::string text(MobileUplink::TEXT_MAX, 'x');
        const size_t count = uplink.text(GROUP, text.c_str(), REFERENCE);
        REQUIRE(count == 5);
        auto h = receive(uplink, count);
        REQUIRE(h->texts.size() == 1);
        REQUIRE(h->texts[0] == text);
    }

    SECTION("a text without its end is not delivered")
    {
        REQUIRE(uplink.text(UNIT, "Hello TETRA", REFERENCE) == 2);
        auto h = receive(uplink, 1);
        REQUIRE(h->texts.empty());
    }
}

TEST_CASE("TETRA mobile's mobility messages reach a base station's layer 3",
          "[tetra][mobile]")
{
    MobileUplink uplink;
    uplink.init(OUR_ISSI);

    REQUIRE(uplink.locationUpdate(MobileUplink::Update::ATTACH) == 1);
    auto h = receive(uplink, 1);
    REQUIRE(h->pdus.size() == 1);
    REQUIRE(h->pdus[0].proto == TETRA_PROTO_MM);
    REQUIRE(h->pdus[0].type == PDU_LOCATION_UPDATE);
    REQUIRE(h->pdus[0].addr == OUR_ISSI);

    const size_t count = uplink.groupAttachment(GROUP, true);
    REQUIRE(count == 2);
    h = receive(uplink, count);
    REQUIRE(h->pdus.size() == 1);
    REQUIRE(h->pdus[0].proto == TETRA_PROTO_MM);
    REQUIRE(h->pdus[0].type == PDU_GROUP_ATTACH);
    REQUIRE(h->pdus[0].addr == OUR_ISSI);
}

TEST_CASE("TETRA mobile's control burst carries its block", "[tetra][mobile]")
{
    MobileUplink uplink;
    uplink.init(OUR_ISSI);
    REQUIRE(uplink.setup(GROUP, true) == 1);

    uint8_t burst[MobileUplink::BURST_BITS];
    uint8_t other[MobileUplink::BURST_BITS];
    MobileUplink::controlBurst(uplink[0], 901, 9999, 5, burst);
    MobileUplink::controlBurst(uplink[0], 901, 9999, 6, other);

    // Bits only, and scrambled with the colour code of the cell
    size_t differ = 0;
    for (size_t i = 0; i < MobileUplink::BURST_BITS; i++) {
        REQUIRE(burst[i] <= 1);
        differ += (burst[i] != other[i]) ? 1 : 0;
    }
    REQUIRE(differ > 20);
}
