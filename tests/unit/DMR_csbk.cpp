/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <vector>

#include "protocols/DMR/Csbk.h"
#include "protocols/DMR/LinkControl.h"

/*
 * The vectors are blocks as the HR_C6000 handed them up on the bench
 * (2026-12-02), CRC left out, from OAT's generator: 1234567 is 0x12D687.
 */

using Bytes = std::vector<uint8_t>;

static struct dmrCsbk parse(const Bytes &block)
{
    struct dmrCsbk csbk;
    memset(&csbk, 0xAA, sizeof(csbk));
    dmrCsbk_parse(block.data(), &csbk);
    return csbk;
}

static Bytes build(const struct dmrCsbk &csbk)
{
    Bytes block(DMR_CSBK_LENGTH, 0xAA);
    dmrCsbk_build(&csbk, block.data());
    return block;
}

TEST_CASE("DMR CSBK generic form parses and builds back", "[dmr][csbk]")
{
    const Bytes block = { 0xBE, 0x00, 0x01, 0x02, 0x12,
                          0xD6, 0x87, 0x2F, 0x51, 0x4B };
    struct dmrCsbk csbk = parse(block);

    // Undefined opcode 0x3E, last block, standard feature set
    REQUIRE(csbk.lastBlock);
    REQUIRE_FALSE(csbk.protect);
    REQUIRE(csbk.opcode == 0x3E);
    REQUIRE(csbk.fid == DMR_FID_STANDARD);
    REQUIRE(csbk.data[0] == 0x01);
    REQUIRE(csbk.data[1] == 0x02);
    REQUIRE(dmrCsbk_target(&csbk) == 1234567);
    REQUIRE(dmrCsbk_source(&csbk) == 3101003);
    REQUIRE(build(csbk) == block);

    // The protect flag, and a manufacturer's feature set
    const Bytes vendor = { 0x7E, 0x10, 0x00, 0x00, 0x00,
                           0x00, 0x00, 0x00, 0x00, 0x00 };
    csbk = parse(vendor);
    REQUIRE_FALSE(csbk.lastBlock);
    REQUIRE(csbk.protect);
    REQUIRE(csbk.opcode == 0x3E);
    REQUIRE(csbk.fid == 0x10);
    REQUIRE(build(csbk) == vendor);
}

TEST_CASE("DMR CSBK BS_Dwn_Act", "[dmr][csbk]")
{
    const Bytes block = { 0xB8, 0x00, 0x00, 0x00, 0x12,
                          0xD6, 0x87, 0x12, 0xD6, 0x87 };
    struct dmrCsbk csbk = parse(block);
    REQUIRE(csbk.opcode == DMR_CSBKO_BS_DWN_ACT);

    struct dmrBsDwnAct act;
    REQUIRE(dmrCsbk_parseBsDwnAct(&csbk, &act) == 0);
    REQUIRE(act.bsId == 1234567);
    REQUIRE(act.srcId == 1234567);

    struct dmrCsbk out;
    dmrCsbk_buildBsDwnAct(&out, &act);
    REQUIRE(build(out) == block);

    // The repeater wake-up is one, to every repeater
    uint8_t wakeup[DMR_CSBK_LENGTH];
    dmr_buildWakeupCsbk(wakeup, 3101003);
    dmrCsbk_parse(wakeup, &csbk);
    REQUIRE(dmrCsbk_parseBsDwnAct(&csbk, &act) == 0);
    REQUIRE(act.bsId == 0xFFFFFF);
    REQUIRE(act.srcId == 3101003);
}

TEST_CASE("DMR CSBK UU_V_Req", "[dmr][csbk]")
{
    const Bytes block = { 0x84, 0x00, 0x00, 0x00, 0x12,
                          0xD6, 0x87, 0x2F, 0x51, 0x4B };
    struct dmrCsbk csbk = parse(block);

    struct dmrUuVoice req;
    REQUIRE(dmrCsbk_parseUuVReq(&csbk, &req) == 0);
    REQUIRE(req.dstId == 1234567);
    REQUIRE(req.srcId == 3101003);
    REQUIRE(req.serviceOptions == 0);
    REQUIRE(req.answer == 0);

    struct dmrCsbk out;
    dmrCsbk_buildUuVReq(&out, &req);
    REQUIRE(build(out) == block);

    // Service options go in octet 2; octet 3 stays reserved
    req.serviceOptions = 0x40;
    req.answer = DMR_ANSWER_PROCEED;
    dmrCsbk_buildUuVReq(&out, &req);
    Bytes sent = build(out);
    REQUIRE(sent[2] == 0x40);
    REQUIRE(sent[3] == 0x00);
}

TEST_CASE("DMR CSBK UU_Ans_Rsp", "[dmr][csbk]")
{
    struct dmrUuVoice rsp = {};
    rsp.dstId = 3101003;
    rsp.srcId = 1234567;
    rsp.answer = DMR_ANSWER_DENY;

    struct dmrCsbk csbk;
    dmrCsbk_buildUuAnsRsp(&csbk, &rsp);
    const Bytes expected = { 0x85, 0x00, 0x00, 0x21, 0x2F,
                             0x51, 0x4B, 0x12, 0xD6, 0x87 };
    REQUIRE(build(csbk) == expected);

    struct dmrUuVoice back;
    REQUIRE(dmrCsbk_parseUuAnsRsp(&csbk, &back) == 0);
    REQUIRE(back.dstId == 3101003);
    REQUIRE(back.srcId == 1234567);
    REQUIRE(back.answer == DMR_ANSWER_DENY);
}

TEST_CASE("DMR CSBK NACK_Rsp puts the source address first", "[dmr][csbk]")
{
    // Feature Not Supported for a UU_V_Req, from 1234567 to 3101003
    struct dmrNackRsp nack = {};
    nack.dstId = 3101003;
    nack.srcId = 1234567;
    nack.serviceType = DMR_CSBKO_UU_V_REQ;
    nack.reason = DMR_REASON_NOT_SUPPORTED;
    nack.msSourced = true;

    struct dmrCsbk csbk;
    dmrCsbk_buildNackRsp(&csbk, &nack);
    const Bytes expected = { 0xA6, 0x00, 0xC4, 0x21, 0x12,
                             0xD6, 0x87, 0x2F, 0x51, 0x4B };
    REQUIRE(build(csbk) == expected);
    REQUIRE(dmrCsbk_target(&csbk) == 3101003);
    REQUIRE(dmrCsbk_source(&csbk) == 1234567);

    struct dmrNackRsp back;
    struct dmrCsbk received = parse(expected);
    REQUIRE(dmrCsbk_parseNackRsp(&received, &back) == 0);
    REQUIRE(back.dstId == 3101003);
    REQUIRE(back.srcId == 1234567);
    REQUIRE(back.serviceType == DMR_CSBKO_UU_V_REQ);
    REQUIRE(back.reason == DMR_REASON_NOT_SUPPORTED);
    REQUIRE(back.msSourced);

    // From a repeater; the service type keeps to its six bits
    nack.msSourced = false;
    nack.serviceType = 0xFE;
    dmrCsbk_buildNackRsp(&csbk, &nack);
    REQUIRE(build(csbk)[2] == 0xBE);
}

TEST_CASE("DMR CSBK Pre_CSBK", "[dmr][csbk]")
{
    const Bytes block = { 0xBD, 0x00, 0x80, 0x03, 0x12,
                          0xD6, 0x87, 0x2F, 0x51, 0x4B };
    struct dmrCsbk csbk = parse(block);

    struct dmrPreCsbk pre;
    REQUIRE(dmrCsbk_parsePreCsbk(&csbk, &pre) == 0);
    REQUIRE(pre.dataFollows);
    REQUIRE_FALSE(pre.groupTarget);
    REQUIRE(pre.blocksToFollow == 3);
    REQUIRE(pre.dstId == 1234567);
    REQUIRE(pre.srcId == 3101003);

    struct dmrCsbk out;
    dmrCsbk_buildPreCsbk(&out, &pre);
    REQUIRE(build(out) == block);

    pre.dataFollows = false;
    pre.groupTarget = true;
    dmrCsbk_buildPreCsbk(&out, &pre);
    REQUIRE(build(out)[2] == 0x40);
}

TEST_CASE("DMR CSBK parsers refuse other opcodes and feature sets",
          "[dmr][csbk]")
{
    const Bytes undefined = { 0xBE, 0x00, 0x00, 0x00, 0x12,
                              0xD6, 0x87, 0x2F, 0x51, 0x4B };
    struct dmrCsbk csbk = parse(undefined);

    struct dmrBsDwnAct act = { 1, 2 };
    struct dmrUuVoice uu = { 1, 2, 3, 4 };
    struct dmrNackRsp nack = { 1, 2, 3, 4, true };
    struct dmrPreCsbk pre = { 1, 2, 3, true, true };

    REQUIRE(dmrCsbk_parseBsDwnAct(&csbk, &act) == -EINVAL);
    REQUIRE(dmrCsbk_parseUuVReq(&csbk, &uu) == -EINVAL);
    REQUIRE(dmrCsbk_parseUuAnsRsp(&csbk, &uu) == -EINVAL);
    REQUIRE(dmrCsbk_parseNackRsp(&csbk, &nack) == -EINVAL);
    REQUIRE(dmrCsbk_parsePreCsbk(&csbk, &pre) == -EINVAL);

    // Untouched on failure
    REQUIRE(act.bsId == 1);
    REQUIRE(uu.answer == 4);
    REQUIRE(nack.reason == 4);
    REQUIRE(pre.blocksToFollow == 3);

    // A standard opcode under a manufacturer's feature set is not the PDU
    const Bytes vendor = { 0x84, 0x10, 0x00, 0x00, 0x12,
                           0xD6, 0x87, 0x2F, 0x51, 0x4B };
    csbk = parse(vendor);
    REQUIRE(dmrCsbk_parseUuVReq(&csbk, &uu) == -EINVAL);

    // Nor is a NACK_Rsp: its addresses take the common layout
    const Bytes vendorNack = { 0xA6, 0x10, 0x00, 0x00, 0x12,
                               0xD6, 0x87, 0x2F, 0x51, 0x4B };
    csbk = parse(vendorNack);
    REQUIRE(dmrCsbk_target(&csbk) == 1234567);
}
