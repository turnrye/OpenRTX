/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>
#include <vector>

#include "protocols/DMR/CsbkControl.h"

using Bytes = std::vector<uint8_t>;

static constexpr uint32_t OWN_ID = 1234567; // 0x12D687
static constexpr uint32_t CALLER = 3101003; // 0x2F514B

/* A CSBK burst as the baseband hands it up, its CRC bytes after the block. */
static struct dmrBurst csbkBurst(const Bytes &block, bool locked = true,
                                 bool crcOk = true)
{
    struct dmrBurst b;
    memset(&b, 0, sizeof(b));
    b.kind = DMR_BURST_DATA;
    b.dataType = DMR_DATA_CSBK;
    b.colorCode = 1;
    b.crcOk = crcOk;
    b.locked = locked;
    b.length = DMR_CSBK_LENGTH;
    memcpy(b.data, block.data(), block.size());
    return b;
}

/* The bench vectors: an undefined opcode, a presence check, a wake-up. */
static const Bytes UNDEFINED = { 0xBE, 0x00, 0x00, 0x00, 0x12,
                                 0xD6, 0x87, 0x2F, 0x51, 0x4B };
static const Bytes UU_V_REQ = { 0x84, 0x00, 0x00, 0x00, 0x12,
                                0xD6, 0x87, 0x2F, 0x51, 0x4B };
static const Bytes BS_DWN_ACT = { 0xB8, 0x00, 0x00, 0x00, 0x12,
                                  0xD6, 0x87, 0x12, 0xD6, 0x87 };

static enum dmrCsbkRoute take(struct dmrCsbkRx &rx, const Bytes &block,
                              long long now, bool locked = true,
                              bool crcOk = true)
{
    struct dmrBurst b = csbkBurst(block, locked, crcOk);
    struct dmrCsbk csbk;
    return dmrCsbkRx_take(&rx, &b, OWN_ID, now, &csbk);
}

TEST_CASE("DMR CSBK RX owes Feature Not Supported for an unsupported service",
          "[dmr][csbk]")
{
    struct dmrCsbkRx rx;
    dmrCsbkRx_reset(&rx);

    struct dmrBurst b = csbkBurst(UNDEFINED);
    struct dmrCsbk csbk;
    REQUIRE(dmrCsbkRx_take(&rx, &b, OWN_ID, 0, &csbk) == DMR_CSBK_UNSUPPORTED);
    REQUIRE(csbk.opcode == 0x3E);

    // A presence check is refused the same way
    dmrCsbkRx_reset(&rx);
    REQUIRE(take(rx, UU_V_REQ, 0) == DMR_CSBK_UNSUPPORTED);
}

TEST_CASE("DMR CSBK RX takes the first copy, even before the lock",
          "[dmr][csbk]")
{
    struct dmrCsbkRx rx;
    dmrCsbkRx_reset(&rx);

    REQUIRE(take(rx, UNDEFINED, 1000, false) == DMR_CSBK_UNSUPPORTED);

    // Its repeats, a burst apart, are left out
    REQUIRE(take(rx, UNDEFINED, 1060) == DMR_CSBK_DROP);
    REQUIRE(take(rx, UNDEFINED, 1120) == DMR_CSBK_DROP);

    // One lost in between still makes a repeat, as the gap slides
    REQUIRE(take(rx, UNDEFINED, 1300) == DMR_CSBK_DROP);

    // Asked again after the answer wait: a new request
    REQUIRE(take(rx, UNDEFINED, 1800) == DMR_CSBK_UNSUPPORTED);
}

TEST_CASE("DMR CSBK RX leaves out what failed the check", "[dmr][csbk]")
{
    struct dmrCsbkRx rx;
    dmrCsbkRx_reset(&rx);

    REQUIRE(take(rx, UNDEFINED, 0, false, false) == DMR_CSBK_DROP);
    REQUIRE(take(rx, UNDEFINED, 0, true, false) == DMR_CSBK_DROP);

    // ...without taking it as the first copy
    REQUIRE(take(rx, UNDEFINED, 60) == DMR_CSBK_UNSUPPORTED);
}

TEST_CASE("DMR CSBK RX leaves out other bursts", "[dmr][csbk]")
{
    struct dmrCsbkRx rx;
    dmrCsbkRx_reset(&rx);
    struct dmrCsbk csbk;

    struct dmrBurst b = csbkBurst(UNDEFINED);
    b.dataType = DMR_DATA_HEADER;
    REQUIRE(dmrCsbkRx_take(&rx, &b, OWN_ID, 0, &csbk) == DMR_CSBK_DROP);

    b = csbkBurst(UNDEFINED);
    b.kind = DMR_BURST_EMBEDDED_LC;
    REQUIRE(dmrCsbkRx_take(&rx, &b, OWN_ID, 0, &csbk) == DMR_CSBK_DROP);

    // No content handed over
    b = csbkBurst(UNDEFINED);
    b.length = 0;
    REQUIRE(dmrCsbkRx_take(&rx, &b, OWN_ID, 0, &csbk) == DMR_CSBK_DROP);
}

TEST_CASE("DMR CSBK RX routes by feature set and opcode", "[dmr][csbk]")
{
    struct dmrCsbkRx rx;
    long long now = 0;

    // Each case is a new CSBK, well apart from the last
    auto route = [&](const Bytes &block) {
        dmrCsbkRx_reset(&rx);
        now += 1000;
        return take(rx, block, now);
    };

    // A manufacturer's, addressed to us or not: left alone
    Bytes vendor = UNDEFINED;
    vendor[1] = 0x10;
    REQUIRE(route(vendor) == DMR_CSBK_VENDOR);

    // To another station
    Bytes other = UNDEFINED;
    other[6] = 0x88;
    REQUIRE(route(other) == DMR_CSBK_OTHER);

    // Asking no service, though addressed to us
    REQUIRE(route(BS_DWN_ACT) == DMR_CSBK_OTHER);
    const uint8_t quiet[] = { DMR_CSBKO_UU_ANS_RSP, DMR_CSBKO_CT_CSBK,
                              DMR_CSBKO_PRE_CSBK };
    for (uint8_t opcode : quiet) {
        Bytes block = UNDEFINED;
        block[0] = 0x80 | opcode;
        REQUIRE(route(block) == DMR_CSBK_OTHER);
    }

    // A NACK_Rsp to us, which has its target in octets 7 to 9
    const Bytes nack = { 0xA6, 0x00, 0xC4, 0x21, 0x2F,
                         0x51, 0x4B, 0x12, 0xD6, 0x87 };
    REQUIRE(route(nack) == DMR_CSBK_OTHER);
}

TEST_CASE("DMR CSBK RX owes nothing to a radio without an ID", "[dmr][csbk]")
{
    struct dmrCsbkRx rx;
    dmrCsbkRx_reset(&rx);

    Bytes toZero = UNDEFINED;
    toZero[4] = toZero[5] = toZero[6] = 0x00;
    struct dmrBurst b = csbkBurst(toZero);
    struct dmrCsbk csbk;
    REQUIRE(dmrCsbkRx_take(&rx, &b, 0, 0, &csbk) == DMR_CSBK_OTHER);
}

TEST_CASE("DMR CSBK RX builds the Feature Not Supported answer", "[dmr][csbk]")
{
    struct dmrCsbk request;
    dmrCsbk_parse(UU_V_REQ.data(), &request);

    Bytes answer(DMR_CSBK_LENGTH);
    dmrCsbkRx_buildFns(&request, OWN_ID, answer.data());

    // NACK_Rsp, MS sourced, service UU_V_Req, reason 0x21, from us to it
    const Bytes expected = { 0xA6, 0x00, 0xC4, 0x21, 0x12,
                             0xD6, 0x87, 0x2F, 0x51, 0x4B };
    REQUIRE(answer == expected);

    // The undefined opcode is named as the service
    dmrCsbk_parse(UNDEFINED.data(), &request);
    dmrCsbkRx_buildFns(&request, OWN_ID, answer.data());
    REQUIRE(answer[2] == 0xFE);
    REQUIRE(answer[3] == DMR_REASON_NOT_SUPPORTED);
}
