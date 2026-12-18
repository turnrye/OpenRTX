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

/*
 * The signalling service vectors follow the layouts of RadioFoundry's
 * docs/spec/dmr-data.md section 4 and dmr-emergency.md section 2: 3101003,
 * 0x2F514B, alerts, checks or alarms 1234567, 0x12D687.
 */
static struct dmrSignal parseSignal(const Bytes &block)
{
    struct dmrCsbk csbk = parse(block);
    struct dmrSignal sig;
    memset(&sig, 0xAA, sizeof(sig));
    REQUIRE(dmrCsbk_parseSignal(&csbk, &sig) == 0);
    return sig;
}

static Bytes buildSignal(const struct dmrSignal &sig)
{
    struct dmrCsbk csbk;
    dmrCsbk_buildSignal(&csbk, &sig);
    return build(csbk);
}

TEST_CASE("DMR CSBK call alert and its acknowledgement", "[dmr][csbk]")
{
    const Bytes alert = { 0x9F, 0x00, 0x00, 0x00, 0x12,
                          0xD6, 0x87, 0x2F, 0x51, 0x4B };
    struct dmrSignal sig = parseSignal(alert);
    REQUIRE(sig.kind == DMR_SIGNAL_CALL_ALERT);
    REQUIRE(sig.dstId == 1234567);
    REQUIRE(sig.srcId == 3101003);
    REQUIRE(sig.fid == DMR_FID_STANDARD);
    REQUIRE(buildSignal(sig) == alert);

    // The acknowledgement goes back to the caller, first
    const Bytes ack = { 0xA0, 0x10, 0x00, 0x00, 0x2F,
                        0x51, 0x4B, 0x12, 0xD6, 0x87 };
    sig = parseSignal(ack);
    REQUIRE(sig.kind == DMR_SIGNAL_CALL_ALERT_ACK);
    REQUIRE(sig.dstId == 3101003);
    REQUIRE(sig.srcId == 1234567);
    REQUIRE(sig.fid == DMR_FID_MOTOROLA);
    REQUIRE(buildSignal(sig) == ack);
}

TEST_CASE("DMR CSBK radio check keeps the checking radio first", "[dmr][csbk]")
{
    // 3101003 checks 1234567
    const Bytes check = { 0xA4, 0x10, 0x00, 0x00, 0x2F,
                          0x51, 0x4B, 0x12, 0xD6, 0x87 };
    struct dmrSignal sig = parseSignal(check);
    REQUIRE(sig.kind == DMR_SIGNAL_RADIO_CHECK);
    REQUIRE(sig.dstId == 1234567);
    REQUIRE(sig.srcId == 3101003);
    REQUIRE(sig.fid == DMR_FID_MOTOROLA);
    REQUIRE(buildSignal(sig) == check);

    // The answer: the same addresses, the top bit of octet 3 set
    const Bytes answer = { 0xA4, 0x10, 0x00, 0x80, 0x2F,
                           0x51, 0x4B, 0x12, 0xD6, 0x87 };
    sig = parseSignal(answer);
    REQUIRE(sig.kind == DMR_SIGNAL_RADIO_CHECK_ACK);
    REQUIRE(sig.dstId == 3101003);
    REQUIRE(sig.srcId == 1234567);
    REQUIRE(buildSignal(sig) == answer);

    // Under the standard feature set too
    Bytes standard = check;
    standard[1] = 0x00;
    sig = parseSignal(standard);
    REQUIRE(sig.kind == DMR_SIGNAL_RADIO_CHECK);
    REQUIRE(sig.fid == DMR_FID_STANDARD);
    REQUIRE(buildSignal(sig) == standard);
}

TEST_CASE("DMR CSBK emergency alarm", "[dmr][csbk]")
{
    // 1234567 to talkgroup 9
    const Bytes group = { 0xA7, 0x10, 0x00, 0x00, 0x00,
                          0x00, 0x09, 0x12, 0xD6, 0x87 };
    struct dmrSignal sig = parseSignal(group);
    REQUIRE(sig.kind == DMR_SIGNAL_EMERGENCY_ALARM);
    REQUIRE(sig.groupTarget);
    REQUIRE(sig.dstId == 9);
    REQUIRE(sig.srcId == 1234567);
    REQUIRE(buildSignal(sig) == group);

    // To a radio, octet 2's top bit set
    const Bytes individual = { 0xA7, 0x00, 0x80, 0x00, 0x2F,
                               0x51, 0x4B, 0x12, 0xD6, 0x87 };
    sig = parseSignal(individual);
    REQUIRE_FALSE(sig.groupTarget);
    REQUIRE(sig.dstId == 3101003);
    REQUIRE(sig.fid == DMR_FID_STANDARD);
    REQUIRE(buildSignal(sig) == individual);
}

TEST_CASE("DMR CSBK signalling parser refuses everything else", "[dmr][csbk]")
{
    struct dmrSignal sig = {};
    sig.dstId = 1;

    // Not a signalling opcode
    struct dmrCsbk csbk =
        parse({ 0xBE, 0x00, 0x00, 0x00, 0x12, 0xD6, 0x87, 0x2F, 0x51, 0x4B });
    REQUIRE(dmrCsbk_parseSignal(&csbk, &sig) == -EINVAL);

    // Another maker's feature set
    csbk =
        parse({ 0x9F, 0x68, 0x00, 0x00, 0x12, 0xD6, 0x87, 0x2F, 0x51, 0x4B });
    REQUIRE(dmrCsbk_parseSignal(&csbk, &sig) == -EINVAL);

    // An extended function other than the radio check: stun, and its answer
    csbk =
        parse({ 0xA4, 0x10, 0x00, 0x7F, 0x2F, 0x51, 0x4B, 0x12, 0xD6, 0x87 });
    REQUIRE(dmrCsbk_parseSignal(&csbk, &sig) == -ENOTSUP);
    csbk =
        parse({ 0xA4, 0x10, 0x00, 0xFF, 0x2F, 0x51, 0x4B, 0x12, 0xD6, 0x87 });
    REQUIRE(dmrCsbk_parseSignal(&csbk, &sig) == -ENOTSUP);

    REQUIRE(sig.dstId == 1);
}
