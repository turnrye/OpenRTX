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

#include "protocols/DMR/CsbkService.h"

/*
 * 1234567 (0x12D687) is this radio, 3101003 (0x2F514B) another, as in the
 * CSBK vectors; the layouts are those of DMR_csbk.cpp.
 */

using Bytes = std::vector<uint8_t>;

static constexpr uint32_t OWN_ID = 1234567;
static constexpr uint32_t OTHER = 3101003;

static const Bytes CHECK_OF_US = { 0xA4, 0x10, 0x00, 0x00, 0x2F,
                                   0x51, 0x4B, 0x12, 0xD6, 0x87 };
static const Bytes ALERT_TO_US = { 0x9F, 0x00, 0x00, 0x00, 0x12,
                                   0xD6, 0x87, 0x2F, 0x51, 0x4B };

static struct dmrRxFilter filter(bool promiscuous = false,
                                 uint32_t talkgroup = 9)
{
    struct dmrRxFilter f;
    f.promiscuous = promiscuous;
    f.ownId = OWN_ID;
    f.talkgroup = talkgroup;
    return f;
}

static struct dmrSignal makeSignal(enum dmrSignalKind kind, uint32_t dst,
                                   uint32_t src, bool group = false)
{
    struct dmrSignal sig = {};
    sig.kind = kind;
    sig.dstId = dst;
    sig.srcId = src;
    sig.fid = DMR_FID_MOTOROLA;
    sig.groupTarget = group;
    return sig;
}

static struct dmrCsbk csbk(const Bytes &block)
{
    struct dmrCsbk out;
    dmrCsbk_parse(block.data(), &out);
    return out;
}

TEST_CASE("DMR services ask an answer of a radio check of this radio",
          "[dmr][csbk][service]")
{
    struct dmrRxFilter f = filter();
    struct dmrSignal sig = makeSignal(DMR_SIGNAL_RADIO_CHECK, OWN_ID, OTHER);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_ANSWER);

    // Of another radio, or our own back through a repeater
    sig.dstId = 7;
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_NOTHING);
    sig = makeSignal(DMR_SIGNAL_RADIO_CHECK, OTHER, OWN_ID);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_NOTHING);

    // Answers ask nothing, even to us
    sig = makeSignal(DMR_SIGNAL_RADIO_CHECK_ACK, OWN_ID, OTHER);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_NOTHING);
    sig = makeSignal(DMR_SIGNAL_CALL_ALERT_ACK, OWN_ID, OTHER);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_NOTHING);

    // Nor anything of a radio without an ID
    f.ownId = 0;
    sig = makeSignal(DMR_SIGNAL_RADIO_CHECK, 0, OTHER);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_NOTHING);
}

TEST_CASE("DMR services tell a call alert to this radio",
          "[dmr][csbk][service]")
{
    struct dmrRxFilter f = filter(true);
    struct dmrSignal sig = makeSignal(DMR_SIGNAL_CALL_ALERT, OWN_ID, OTHER);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_ALERT);

    // Taking every call does not make another's alert ours
    sig.dstId = 7;
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_NOTHING);
}

TEST_CASE("DMR services tell the emergency alarms this radio hears",
          "[dmr][csbk][service]")
{
    struct dmrRxFilter f = filter();

    // To our talkgroup, to every radio, to us
    struct dmrSignal sig = makeSignal(DMR_SIGNAL_EMERGENCY_ALARM, 9, OTHER,
                                      true);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_ALARM);
    sig.dstId = 0xFFFFFF;
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_ALARM);
    sig = makeSignal(DMR_SIGNAL_EMERGENCY_ALARM, OWN_ID, OTHER);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_ALARM);

    // Not to another group, unless every call is taken
    sig = makeSignal(DMR_SIGNAL_EMERGENCY_ALARM, 91, OTHER, true);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_NOTHING);
    f.promiscuous = true;
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_ALARM);

    // Never to another radio, nor our own alarm repeated back
    sig = makeSignal(DMR_SIGNAL_EMERGENCY_ALARM, 7, OTHER);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_NOTHING);
    sig = makeSignal(DMR_SIGNAL_EMERGENCY_ALARM, 9, OWN_ID, true);
    REQUIRE(dmrService_classify(&sig, &f) == DMR_SERVICE_ASKS_NOTHING);
}

TEST_CASE("DMR services answer with the request's feature set",
          "[dmr][csbk][service]")
{
    struct dmrSignal req;
    struct dmrCsbk in = csbk(CHECK_OF_US);
    REQUIRE(dmrCsbk_parseSignal(&in, &req) == 0);

    Bytes answer(DMR_CSBK_LENGTH);
    dmrService_buildAnswer(&req, OWN_ID, answer.data());
    const Bytes checked = { 0xA4, 0x10, 0x00, 0x80, 0x2F,
                            0x51, 0x4B, 0x12, 0xD6, 0x87 };
    REQUIRE(answer == checked);

    in = csbk(ALERT_TO_US);
    REQUIRE(dmrCsbk_parseSignal(&in, &req) == 0);
    dmrService_buildAnswer(&req, OWN_ID, answer.data());
    const Bytes acked = { 0xA0, 0x00, 0x00, 0x00, 0x2F,
                          0x51, 0x4B, 0x12, 0xD6, 0x87 };
    REQUIRE(answer == acked);
}

TEST_CASE("DMR service request sends a radio check until answered",
          "[dmr][csbk][service]")
{
    struct dmrServiceRequest req;
    dmrServiceRequest_start(&req, DMR_SERVICE_RADIO_CHECK, OTHER, false, OWN_ID,
                            1000);
    REQUIRE(req.result == DMR_SERVICE_RUNNING);
    REQUIRE(dmrServiceRequest_due(&req, 1000));

    Bytes block(DMR_CSBK_LENGTH);
    dmrServiceRequest_build(&req, block.data());
    const Bytes check = { 0xA4, 0x10, 0x00, 0x00, 0x12,
                          0xD6, 0x87, 0x2F, 0x51, 0x4B };
    REQUIRE(block == check);

    // An answer before the first try went out is not taken
    const Bytes answer = { 0xA4, 0x10, 0x00, 0x80, 0x12,
                           0xD6, 0x87, 0x2F, 0x51, 0x4B };
    struct dmrCsbk in = csbk(answer);
    REQUIRE_FALSE(dmrServiceRequest_take(&req, &in));

    // The answer wait, T_AckWait
    dmrServiceRequest_sent(&req, 1100);
    REQUIRE_FALSE(dmrServiceRequest_due(&req, 2599));
    REQUIRE(dmrServiceRequest_due(&req, 2600));

    // Our own request back through a repeater is no answer
    in = csbk(check);
    REQUIRE_FALSE(dmrServiceRequest_take(&req, &in));

    // Nor an answer from someone else
    Bytes stranger = answer;
    stranger[9] = 0x4C;
    in = csbk(stranger);
    REQUIRE_FALSE(dmrServiceRequest_take(&req, &in));

    dmrServiceRequest_sent(&req, 2700);
    in = csbk(answer);
    REQUIRE(dmrServiceRequest_take(&req, &in));
    REQUIRE(req.result == DMR_SERVICE_ANSWERED);
    REQUIRE_FALSE(dmrServiceRequest_due(&req, 9000));

    // A second answer, late, is not taken again
    REQUIRE_FALSE(dmrServiceRequest_take(&req, &in));
}

TEST_CASE("DMR service request gives up after three tries",
          "[dmr][csbk][service]")
{
    struct dmrServiceRequest req;
    dmrServiceRequest_start(&req, DMR_SERVICE_CALL_ALERT, OTHER, false, OWN_ID,
                            0);

    Bytes block(DMR_CSBK_LENGTH);
    dmrServiceRequest_build(&req, block.data());
    const Bytes alert = { 0x9F, 0x10, 0x00, 0x00, 0x2F,
                          0x51, 0x4B, 0x12, 0xD6, 0x87 };
    REQUIRE(block == alert);

    long long now = 0;
    int tries = 0;
    while (now < 10000) {
        if (dmrServiceRequest_due(&req, now)) {
            dmrServiceRequest_sent(&req, now);
            tries++;
        }
        now += 10;
    }

    REQUIRE(tries == 3);
    REQUIRE(req.result == DMR_SERVICE_NO_ANSWER);
}

TEST_CASE("DMR service request takes a refusal", "[dmr][csbk][service]")
{
    struct dmrServiceRequest req;
    dmrServiceRequest_start(&req, DMR_SERVICE_CALL_ALERT, OTHER, false, OWN_ID,
                            0);
    dmrServiceRequest_sent(&req, 0);

    // Feature Not Supported for a radio check is not about our alert
    Bytes nack = { 0xA6, 0x00, 0xE4, 0x21, 0x2F, 0x51, 0x4B, 0x12, 0xD6, 0x87 };
    struct dmrCsbk in = csbk(nack);
    REQUIRE_FALSE(dmrServiceRequest_take(&req, &in));
    REQUIRE(req.result == DMR_SERVICE_RUNNING);

    nack[2] = 0xDF; // Service type: call alert
    in = csbk(nack);
    REQUIRE(dmrServiceRequest_take(&req, &in));
    REQUIRE(req.result == DMR_SERVICE_REFUSED);
}

TEST_CASE("DMR service request sends an alarm three times, a second apart",
          "[dmr][csbk][service]")
{
    struct dmrServiceRequest req;
    dmrServiceRequest_start(&req, DMR_SERVICE_EMERGENCY_ALARM, 9, true, OWN_ID,
                            0);

    Bytes block(DMR_CSBK_LENGTH);
    dmrServiceRequest_build(&req, block.data());
    const Bytes alarm = { 0xA7, 0x10, 0x00, 0x00, 0x00,
                          0x00, 0x09, 0x12, 0xD6, 0x87 };
    REQUIRE(block == alarm);

    std::vector<long long> sent;
    for (long long now = 0; now < 10000; now += 10) {
        if (dmrServiceRequest_due(&req, now)) {
            dmrServiceRequest_sent(&req, now);
            sent.push_back(now);
        }
    }

    REQUIRE(sent == std::vector<long long>({ 0, 1000, 2000 }));
    REQUIRE(req.result == DMR_SERVICE_SENT);

    // Nothing answers an alarm
    struct dmrServiceRequest again;
    dmrServiceRequest_start(&again, DMR_SERVICE_EMERGENCY_ALARM, OTHER, false,
                            OWN_ID, 0);
    dmrServiceRequest_sent(&again, 0);
    const Bytes ack = { 0xA0, 0x10, 0x00, 0x00, 0x12,
                        0xD6, 0x87, 0x2F, 0x51, 0x4B };
    struct dmrCsbk in = csbk(ack);
    REQUIRE_FALSE(dmrServiceRequest_take(&again, &in));

    // To a radio, octet 2's top bit set
    dmrServiceRequest_build(&again, block.data());
    REQUIRE(block[2] == 0x80);
}

TEST_CASE("DMR service request ends when a try cannot go out",
          "[dmr][csbk][service]")
{
    struct dmrServiceRequest req;
    dmrServiceRequest_start(&req, DMR_SERVICE_RADIO_CHECK, OTHER, false, OWN_ID,
                            0);
    dmrServiceRequest_fail(&req, -EBUSY);
    REQUIRE(req.result == DMR_SERVICE_NOT_SENT);
    REQUIRE_FALSE(dmrServiceRequest_due(&req, 0));

    // A repeater that did not wake up is told apart
    dmrServiceRequest_start(&req, DMR_SERVICE_CALL_ALERT, OTHER, false, OWN_ID,
                            0);
    dmrServiceRequest_fail(&req, -EHOSTUNREACH);
    REQUIRE(req.result == DMR_SERVICE_NO_REPEATER);
    REQUIRE_FALSE(dmrServiceRequest_due(&req, 0));
}
