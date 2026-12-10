/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <tetra/tetra.h>
#include <tetra/tetra_sds.h>
#include <tetra/tetra_speech.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

// The uplink side of libtetra's receiver, which the base station runs
extern "C" {
#include "tmo_int.h"
}

#include "TetraSignal.hpp"
#include "protocols/TETRA/MobileTransmitter.hpp"

using TETRA::Mobile;
using TETRA::MobileTransmitter;
using TETRA::MobileUplink;

static constexpr uint16_t MCC = 901;
static constexpr uint16_t MNC = 9999;
static constexpr uint8_t COLOUR = 5;
static constexpr uint16_t CARRIER = 1000;
static constexpr uint16_t TRAFFIC_CARRIER = 1002;
static constexpr uint32_t OUR_ISSI = 1001;
static constexpr uint32_t GROUP = 5000;
static constexpr uint32_t UNIT = 2002;
static constexpr uint16_t CALL_ID = 77;
static constexpr uint16_t OTHER_CALL = 78;
static constexpr uint16_t STATUS = 32770;
static constexpr uint8_t SLOTS = 4;         // of a frame
static constexpr uint8_t MM_LOCATION = 2;   // U-LOCATION UPDATE DEMAND
static constexpr uint8_t MM_ATTACH = 7;     // U-ATTACH/DETACH GROUP IDENTITY
static constexpr uint8_t MM_GROUP_ACK = 8;  // its acknowledgement
static constexpr uint8_t CAUSE_UNKNOWN = 1; // ITSI/ATSI unknown
static constexpr size_t SECOND = 18;        // frames, about
static constexpr size_t SENDINGS = 5;       // Nu of the test cell
static constexpr uint8_t LLC_BL_DATA = 1;   // link header types
static constexpr uint8_t LLC_BL_ACK = 3;
static constexpr uint8_t MAC_CAPACITY_REQUEST = 3; // as libtetra reports it
static constexpr size_t SLOT_BITS = 510;
static const char TEXT[] = "On my way, ten minutes";

// How the base station of the test treats a registration
enum class Admission {
    ACCEPT,
    REJECT,
    AUTHENTICATE,
};

// A cell and the mobile under test, joined at the level of bits: the
// downlink into the mobile's receiver, its bursts into the cell's
struct world {
    world() : downlink(MCC, MNC, COLOUR, CARRIER)
    {
    }

    TetraDownlink downlink;
    std::unique_ptr<struct tetra_tmo_rx> mobileRx; // receiver of the mobile
    std::unique_ptr<struct tetra_tmo_rx> cellRx;   // uplink side of the cell
    MobileTransmitter tx;
    Mobile &mobile = tx.station();
    std::vector<uint8_t> uplink; // bits of the uplink not yet heard
    size_t uplinkAt = 0;         // bit of the uplink they start at
    size_t downAt = 0;           // bits of the downlink sent
    size_t mistimed = 0;         // bursts not at the time of their slot
    size_t spoken = 0;           // speech frames given to the mobile
    bool silent = false;         // the microphone gives nothing
    std::vector<MobileTransmitter::Burst> kinds; // bursts the mobile sent
    std::vector<struct tetra_speech> speech;     // speech the cell heard
    struct tetra_speech_ws speechWs;
    Admission admission = Admission::ACCEPT;
    uint32_t group = GROUP;
    bool mute = false;            // the cell acknowledges nothing in the link
    bool reports = true;          // the cell reports the delivery of a text
    bool grants = true;           // the cell grants the slots asked for
    std::vector<uint8_t> numbers; // N(S) of the messages the cell heard
    std::vector<uint8_t> acks;    // N(R) of the acknowledgements it heard
    size_t deaf = 0;              // uplink messages the cell still misses
    bool hearing = true;          // the cell hears the current one
    size_t uplinkMessages;        // messages the mobile sent
    size_t locations;             // location updates the cell heard
    std::vector<struct tetra_call> calls; // call control the cell heard
    std::vector<uint16_t> statuses;       // statuses the cell heard
    std::vector<std::string> texts;       // texts the cell heard
    std::vector<uint8_t> receipts;        // references of the receipts it heard
    size_t groupAcks = 0;                 // acknowledgements of groups assigned
};

// The downlink as the mobile's receiver decodes it
static void onDownlink(void *user, const struct tetra_event *ev)
{
    static_cast<struct world *>(user)->tx.event(*ev);
}

// The slot of a call the cell assigns, as the operating mode follows it
static bool onRetune(void *user, const struct tetra_retune *retune)
{
    struct world *w = static_cast<struct world *>(user);
    uint8_t slot = 0;
    if (retune->reason == TETRA_RETUNE_CALL) {
        while ((slot < SLOTS) && ((retune->timeslots & (1u << slot)) == 0))
            slot++;
        slot++;
    }
    w->tx.setCallSlot(slot);

    return true;
}

static std::vector<uint8_t> speechFrame(const size_t seed)
{
    std::vector<uint8_t> frame(MobileTransmitter::SPEECH_BITS);
    for (size_t i = 0; i < frame.size(); i++)
        frame[i] = (((i * ((seed % 13) + 3)) + seed) % 7) < 3;

    return frame;
}

// What the cell hears on its uplink, and what it answers
static void onUplink(void *user, const struct tetra_event *ev)
{
    struct world *w = static_cast<struct world *>(user);

    switch (ev->type) {
        case TETRA_EV_TRAFFIC: {
            struct tetra_speech frames;
            tetra_speech_decode(&w->speechWs, &ev->u.traffic, &frames);
            w->speech.push_back(frames);
            break;
        }

        case TETRA_EV_PDU:
            if (ev->u.pdu.proto == TETRA_PROTO_MGMT) {
                // A request for slots, which the cell grants
                if ((ev->u.pdu.type == MAC_CAPACITY_REQUEST) && w->grants)
                    w->downlink.slotGrant(ev->u.pdu.addr);
                break;
            }

            if (ev->u.pdu.proto == TETRA_PROTO_LLC) {
                // Type and number of a link header: a BL-DATA is
                // acknowledged, a BL-ACK noted
                const uint8_t header = ev->u.pdu.data[0] >> 3;
                if ((header >> 1) == LLC_BL_DATA) {
                    w->numbers.push_back(header & 1);
                    if (w->mute == false)
                        w->downlink.linkAck(ev->u.pdu.addr, header & 1);
                } else if ((header >> 1) == LLC_BL_ACK) {
                    w->acks.push_back(header & 1);
                }
                break;
            }

            if (ev->u.pdu.proto != TETRA_PROTO_MM)
                break;

            if (ev->u.pdu.type == MM_LOCATION) {
                w->locations++;
                if (w->admission == Admission::ACCEPT)
                    w->downlink.locationAccept(ev->u.pdu.addr);
                else if (w->admission == Admission::REJECT)
                    w->downlink.locationReject(ev->u.pdu.addr, CAUSE_UNKNOWN);
                else
                    w->downlink.authenticationDemand(ev->u.pdu.addr);
            } else if (ev->u.pdu.type == MM_ATTACH) {
                w->downlink.groupAck(ev->u.pdu.addr, false);
            } else if (ev->u.pdu.type == MM_GROUP_ACK) {
                w->groupAcks++;
            }
            break;

        case TETRA_EV_CALL: {
            const struct tetra_call &call = ev->u.call;
            w->calls.push_back(call);
            if (call.what == TETRA_CALL_SETUP) {
                w->downlink.callProceeding(call.src_ssi, CALL_ID);
                w->downlink.connect(call.src_ssi, CALL_ID, false);
            } else if (call.what == TETRA_CALL_TX_DEMAND) {
                w->downlink.txGranted(call.src_ssi, call.call_id, call.src_ssi,
                                      true);
            } else if (call.what == TETRA_CALL_CONNECT) {
                w->downlink.connect(OUR_ISSI, call.call_id, true);
            }
            break;
        }

        case TETRA_EV_SDS: {
            struct tetra_sds_text text;
            char utf8[256];

            // An SDS-REPORT of SDS-TL: protocol, message type, status and
            // reference
            const struct tetra_sds &sds = ev->u.sds;
            if ((sds.type == TETRA_SDS_UDD4) && (sds.nbits >= 32)
                && (sds.data[0] == 0x82) && ((sds.data[1] >> 4) == 1)
                && (sds.data[2] == 0)) {
                w->receipts.push_back(sds.data[3]);
            } else if (ev->u.sds.type == TETRA_SDS_STATUS) {
                w->statuses.push_back(ev->u.sds.status);
            } else if ((tetra_sds_parse_text(&ev->u.sds, &text) == 0)
                       && (tetra_sds_text_utf8(&text, utf8, sizeof(utf8))
                           >= 0)) {
                w->texts.push_back(utf8);
                if ((text.report_req != 0) && w->reports)
                    w->downlink.sdsReport(ev->u.sds.src_ssi, ev->u.sds.dst_ssi,
                                          text.msg_ref, 0);
            }
            break;
        }

        default:
            break;
    }
}

// A burst of the mobile: kept for the uplink of the cell, at its time
static void onBurst(void *user, const MobileTransmitter::Burst kind,
                    const uint8_t *bits, const size_t count,
                    const struct tetra_time &slot, const uint32_t start)
{
    struct world *w = static_cast<struct world *>(user);

    // The uplink slot starts two slots after the one of the downlink with
    // the same number; the cell began with slot 1 of frame 17
    const uint32_t index =
        (((((slot.mn - 1u) * 18) + slot.fn - 17) * 4) + slot.tn - 1);
    if (start != ((index + 2) * SLOT_BITS))
        w->mistimed++;

    w->kinds.push_back(kind);
    if (kind == MobileTransmitter::Burst::NORMAL) {
        if (w->hearing == false)
            return;
    } else if (kind != MobileTransmitter::Burst::TRAFFIC) {
        // The messages the cell is to miss are lost with all their blocks
        w->uplinkMessages++;
        w->hearing = (w->deaf == 0);
        if (w->deaf > 0)
            w->deaf--;
        if (w->hearing == false)
            return;
    }

    const size_t at = start + MobileTransmitter::GUARD_BITS;
    REQUIRE(at >= w->uplinkAt);
    if (w->uplink.size() < (at + count - w->uplinkAt))
        w->uplink.resize(at + count - w->uplinkAt, 0);
    std::copy(bits, bits + count, w->uplink.begin() + (at - w->uplinkAt));
}

// The speech of the mobile: frames told apart by their bits
static bool onSpeech(void *user, uint8_t *frames, size_t count)
{
    struct world *w = static_cast<struct world *>(user);
    if (w->silent)
        return false;

    for (size_t i = 0; i < count; i++) {
        const std::vector<uint8_t> bits = speechFrame(w->spoken++);
        std::copy(bits.begin(), bits.end(),
                  &frames[i * MobileTransmitter::SPEECH_BITS]);
    }

    return true;
}

static std::unique_ptr<struct world> makeWorld(const uint32_t group = GROUP)
{
    auto w = std::make_unique<struct world>();
    w->group = group;
    w->uplinkMessages = 0;
    w->locations = 0;

    struct tetra_rx_config cfg = {};
    cfg.cb = onDownlink;
    cfg.user = w.get();
    cfg.issi = OUR_ISSI;
    cfg.groups = &w->group;
    cfg.ngroups = (group != 0) ? 1 : 0;
    cfg.retune = onRetune;
    w->mobileRx = std::make_unique<struct tetra_tmo_rx>();
    tetra_tmo_init(w->mobileRx.get(), &cfg);

    struct tetra_rx_config cellCfg = {};
    cellCfg.cb = onUplink;
    cellCfg.user = w.get();
    cellCfg.promiscuous = true;
    w->cellRx = std::make_unique<struct tetra_tmo_rx>();
    tetra_tmo_init(w->cellRx.get(), &cellCfg);
    tetra_tmo_set_uplink_cell(w->cellRx.get(), MCC, MNC, COLOUR);

    w->tx.init(OUR_ISSI, group, onBurst, onSpeech, w.get(), SLOT_BITS);
    return w;
}

// The cell hears its uplink up to the time the downlink is at
static void hearUplink(struct world &w)
{
    if (w.uplink.size() < (w.downAt - w.uplinkAt))
        w.uplink.resize(w.downAt - w.uplinkAt, 0);

    const size_t count = w.downAt - w.uplinkAt;
    tetra_tmo_push_bits(w.cellRx.get(), w.uplink.data(), count);
    w.uplink.erase(w.uplink.begin(), w.uplink.begin() + count);
    w.uplinkAt = w.downAt;
}

// Let frames go by: the downlink to the mobile, its bursts to the cell
static void run(struct world &w, const size_t frames)
{
    for (size_t i = 0; i < (frames * SLOTS); i++) {
        w.downlink.run(1);
        const std::vector<uint8_t> bits = w.downlink.take();
        tetra_tmo_push_bits(w.mobileRx.get(), bits.data(), bits.size());
        w.downAt += bits.size();

        // The slot coming in, and the bit of the downlink it started at
        struct tetra_time time;
        int32_t since;
        if (tetra_tmo_slot_time(w.mobileRx.get(), &time, &since))
            w.tx.slot(time, static_cast<uint32_t>(w.downAt - since));
        else
            w.tx.lost();

        hearUplink(w);
    }
}

static std::unique_ptr<struct world> registered()
{
    auto w = makeWorld();
    run(*w, 6 * SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::IDLE);

    return w;
}

static const struct tetra_call *last(const struct world &w,
                                     const enum tetra_call_what what)
{
    for (auto it = w.calls.rbegin(); it != w.calls.rend(); ++it) {
        if (it->what == what)
            return &*it;
    }

    return nullptr;
}

TEST_CASE("TETRA mobile registers with a cell and attaches its group",
          "[tetra][mobile]")
{
    auto w = makeWorld();
    REQUIRE(w->mobile.state() == Mobile::State::NO_CELL);

    run(*w, 6 * SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::IDLE);
    REQUIRE(w->mobile.attached());
    REQUIRE(w->locations == 1);
    REQUIRE(w->uplinkMessages == 2);

    SECTION("and stays quiet afterwards")
    {
        run(*w, 10 * SECOND);
        REQUIRE(w->uplinkMessages == 2);
    }

    SECTION("and registers again when the cell is lost and found")
    {
        tetra_tmo_resync(w->mobileRx.get());
        REQUIRE(w->mobile.state() == Mobile::State::NO_CELL);

        run(*w, 6 * SECOND);
        REQUIRE(w->mobile.state() == Mobile::State::IDLE);
        REQUIRE(w->locations == 2);
    }
}

TEST_CASE("TETRA mobile without a group only registers", "[tetra][mobile]")
{
    auto w = makeWorld(0);
    run(*w, 6 * SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::IDLE);
    REQUIRE(w->mobile.attached() == false);
    REQUIRE(w->uplinkMessages == 1);
}

TEST_CASE("TETRA mobile repeats a registration the cell did not hear",
          "[tetra][mobile]")
{
    auto w = makeWorld();

    SECTION("until it is answered")
    {
        w->deaf = 2;
        run(*w, 10 * SECOND);
        REQUIRE(w->mobile.state() == Mobile::State::IDLE);
        REQUIRE(w->locations == 1);
        REQUIRE(w->uplinkMessages == 4);
    }

    SECTION("a few times, then waits before the next round")
    {
        w->deaf = 100;
        run(*w, 8 * SECOND);
        REQUIRE(w->mobile.state() == Mobile::State::REJECTED);
        REQUIRE(w->uplinkMessages == SENDINGS);

        w->deaf = 0;
        run(*w, 14 * SECOND);
        REQUIRE(w->mobile.state() == Mobile::State::IDLE);
    }
}

TEST_CASE("TETRA mobile takes the refusal of a cell", "[tetra][mobile]")
{
    auto w = makeWorld();

    SECTION("a rejection, with its cause")
    {
        w->admission = Admission::REJECT;
        run(*w, 4 * SECOND);
        REQUIRE(w->mobile.state() == Mobile::State::REJECTED);
        REQUIRE(w->mobile.rejectCause() == CAUSE_UNKNOWN);
        REQUIRE(w->mobile.ptt(true, GROUP, true) == false);
        REQUIRE(w->mobile.sendStatus(UNIT, STATUS) == false);
    }

    SECTION("a demand for authentication, which it cannot answer")
    {
        w->admission = Admission::AUTHENTICATE;
        run(*w, 4 * SECOND);
        REQUIRE(w->mobile.state() == Mobile::State::AUTHENTICATION);

        // It stays silent from there on
        const size_t before = w->uplinkMessages;
        run(*w, 20 * SECOND);
        REQUIRE(w->uplinkMessages == before);
        REQUIRE(w->mobile.ptt(true, GROUP, true) == false);
    }
}

TEST_CASE("TETRA mobile sets up a group call and talks", "[tetra][mobile]")
{
    auto w = registered();

    REQUIRE(w->mobile.ptt(true, GROUP, true));
    REQUIRE(w->mobile.state() == Mobile::State::CALLING);
    run(*w, 3 * SECOND);

    const struct tetra_call *setup = last(*w, TETRA_CALL_SETUP);
    REQUIRE(setup != nullptr);
    REQUIRE(setup->src_ssi == OUR_ISSI);
    REQUIRE(setup->dst_ssi == GROUP);
    REQUIRE(setup->group);
    REQUIRE(w->mobile.state() == Mobile::State::TALKING);
    REQUIRE(w->mobile.callId() == CALL_ID);

    // The release of the PTT ends the talk, not the call
    w->mobile.ptt(false, GROUP, true);
    run(*w, SECOND);
    const struct tetra_call *ceased = last(*w, TETRA_CALL_TX_CEASED);
    REQUIRE(ceased != nullptr);
    REQUIRE(ceased->call_id == CALL_ID);
    REQUIRE(w->mobile.state() == Mobile::State::IN_CALL);

    SECTION("and asks to talk again")
    {
        REQUIRE(w->mobile.ptt(true, GROUP, true));
        REQUIRE(w->mobile.state() == Mobile::State::DEMANDING);
        run(*w, 2 * SECOND);
        const struct tetra_call *demand = last(*w, TETRA_CALL_TX_DEMAND);
        REQUIRE(demand != nullptr);
        REQUIRE(demand->call_id == CALL_ID);
        REQUIRE(w->mobile.state() == Mobile::State::TALKING);
    }

    SECTION("and leaves the call")
    {
        REQUIRE(w->mobile.hangUp());
        run(*w, SECOND);
        const struct tetra_call *release = last(*w, TETRA_CALL_RELEASE);
        REQUIRE(release != nullptr);
        REQUIRE(release->call_id == CALL_ID);
        REQUIRE(w->mobile.state() == Mobile::State::IDLE);
    }

    SECTION("until the cell releases the call")
    {
        w->downlink.release(OUR_ISSI, CALL_ID);
        run(*w, SECOND);
        REQUIRE(w->mobile.state() == Mobile::State::IDLE);
    }
}

TEST_CASE("TETRA mobile gives up a call the cell never answers",
          "[tetra][mobile]")
{
    auto w = registered();
    const size_t before = w->uplinkMessages;

    w->deaf = 100;
    REQUIRE(w->mobile.ptt(true, GROUP, true));
    run(*w, 8 * SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::IDLE);
    REQUIRE(w->uplinkMessages == before + SENDINGS);
}

TEST_CASE("TETRA mobile joins a group call and is granted the talk",
          "[tetra][mobile]")
{
    auto w = registered();

    w->downlink.setup(GROUP, UNIT, true, OTHER_CALL, TRAFFIC_CARRIER, 2, 5);
    run(*w, SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::IN_CALL);
    REQUIRE(w->mobile.callId() == OTHER_CALL);

    w->downlink.txCeased(GROUP, OTHER_CALL);
    run(*w, SECOND);
    REQUIRE(w->mobile.ptt(true, GROUP, true));
    run(*w, 2 * SECOND);
    const struct tetra_call *demand = last(*w, TETRA_CALL_TX_DEMAND);
    REQUIRE(demand != nullptr);
    REQUIRE(demand->call_id == OTHER_CALL);
    REQUIRE(demand->src_ssi == OUR_ISSI);
    REQUIRE(w->mobile.state() == Mobile::State::TALKING);

    // The cell gives the talk to another party
    w->downlink.txGranted(GROUP, OTHER_CALL, UNIT, false);
    run(*w, SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::IN_CALL);
}

TEST_CASE("TETRA mobile forgets a call whose release was lost",
          "[tetra][mobile]")
{
    auto w = registered();

    w->downlink.setup(GROUP, UNIT, true, OTHER_CALL, TRAFFIC_CARRIER, 2, 5);
    run(*w, SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::IN_CALL);

    // Idle again without a word to the cell, and ready for the next call
    const size_t sent = w->uplinkMessages;
    w->mobile.releaseLost();
    REQUIRE(w->mobile.state() == Mobile::State::IDLE);
    REQUIRE(w->mobile.callId() == 0);
    run(*w, SECOND);
    REQUIRE(w->uplinkMessages == sent);

    w->downlink.setup(GROUP, UNIT, true, OTHER_CALL + 1, TRAFFIC_CARRIER, 2, 5);
    run(*w, SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::IN_CALL);
    REQUIRE(w->mobile.callId() == OTHER_CALL + 1);

    // Nothing to forget when idle
    REQUIRE(w->mobile.hangUp());
    w->mobile.releaseLost();
    REQUIRE(w->mobile.state() == Mobile::State::IDLE);
}

TEST_CASE("TETRA mobile answers an individual call", "[tetra][mobile]")
{
    auto w = registered();

    w->downlink.setup(OUR_ISSI, UNIT, false, OTHER_CALL, TRAFFIC_CARRIER, 2, 5);
    run(*w, SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::RINGING);
    REQUIRE(w->mobile.ptt(true, UNIT, false) == false);

    SECTION("and is connected")
    {
        REQUIRE(w->mobile.answer());
        run(*w, 2 * SECOND);
        const struct tetra_call *connect = last(*w, TETRA_CALL_CONNECT);
        REQUIRE(connect != nullptr);
        REQUIRE(connect->call_id == OTHER_CALL);
        REQUIRE(w->mobile.state() == Mobile::State::IN_CALL);
    }

    SECTION("or refuses it")
    {
        REQUIRE(w->mobile.hangUp());
        run(*w, SECOND);
        const struct tetra_call *release = last(*w, TETRA_CALL_RELEASE);
        REQUIRE(release != nullptr);
        REQUIRE(release->call_id == OTHER_CALL);
        REQUIRE(w->mobile.state() == Mobile::State::IDLE);
    }
}

TEST_CASE("TETRA mobile calls a unit", "[tetra][mobile]")
{
    auto w = registered();

    REQUIRE(w->mobile.ptt(true, UNIT, false));
    run(*w, 3 * SECOND);
    const struct tetra_call *setup = last(*w, TETRA_CALL_SETUP);
    REQUIRE(setup != nullptr);
    REQUIRE(setup->dst_ssi == UNIT);
    REQUIRE(setup->group == false);
    REQUIRE(w->mobile.state() == Mobile::State::TALKING);
}

TEST_CASE("TETRA mobile sends a status and a text, and gets the report",
          "[tetra][mobile]")
{
    auto w = registered();
    REQUIRE(w->mobile.delivery() == Mobile::Delivery::NONE);

    REQUIRE(w->mobile.sendStatus(UNIT, STATUS));
    REQUIRE(w->mobile.sendText(UNIT, TEXT));
    REQUIRE(w->mobile.delivery() == Mobile::Delivery::WAITING);
    REQUIRE(w->mobile.sendText(UNIT, "one at a time") == false);
    run(*w, 3 * SECOND);

    REQUIRE(w->statuses.size() == 1);
    REQUIRE(w->statuses[0] == STATUS);
    REQUIRE(w->texts.size() == 1);
    REQUIRE(w->texts[0] == TEXT);
    REQUIRE(w->mobile.delivery() == Mobile::Delivery::DELIVERED);
    REQUIRE(w->mobile.state() == Mobile::State::IDLE);
}

TEST_CASE("TETRA mobile is told when a text was not delivered",
          "[tetra][mobile]")
{
    static constexpr uint8_t FIRST_REFERENCE = 1;
    static constexpr uint8_t NOT_REACHABLE = 0x4A;
    auto w = registered();

    // The cell takes the text, and reports later what became of it
    w->reports = false;
    REQUIRE(w->mobile.sendText(UNIT, TEXT));
    run(*w, SECOND);
    REQUIRE(w->mobile.delivery() == Mobile::Delivery::WAITING);

    w->downlink.sdsReport(OUR_ISSI, UNIT, FIRST_REFERENCE + 1, 0);
    run(*w, SECOND);
    REQUIRE(w->mobile.delivery() == Mobile::Delivery::WAITING);

    w->downlink.sdsReport(OUR_ISSI, UNIT, FIRST_REFERENCE, NOT_REACHABLE);
    run(*w, SECOND);
    REQUIRE(w->mobile.delivery() == Mobile::Delivery::FAILED);
}

TEST_CASE("TETRA mobile reports the receipt of a text that asks for it",
          "[tetra][mobile]")
{
    static constexpr uint8_t REFERENCE = 8; // of the cell's second text
    auto w = registered();

    // No report is asked: none is sent
    w->downlink.sdsText(OUR_ISSI, UNIT, "no need to answer");
    run(*w, 2 * SECOND);
    REQUIRE(w->receipts.empty());

    w->downlink.sdsText(OUR_ISSI, UNIT, "did you get it", true);
    run(*w, 2 * SECOND);
    REQUIRE(w->receipts.size() == 1);
    REQUIRE(w->receipts[0] == REFERENCE);

    // A text to the group is for many: nobody reports
    w->downlink.sdsText(GROUP, UNIT, "all of you", true);
    run(*w, 2 * SECOND);
    REQUIRE(w->receipts.size() == 1);
}

TEST_CASE("TETRA mobile takes the group a cell assigns and gives it back",
          "[tetra][mobile]")
{
    static constexpr uint32_t ASSIGNED = 6000;
    auto w = registered();
    REQUIRE(w->mobile.dynamicGroup() == 0);

    w->downlink.groupAssign(OUR_ISSI, ASSIGNED, false);
    run(*w, 2 * SECOND);
    REQUIRE(w->mobile.dynamicGroup() == ASSIGNED);
    REQUIRE(w->groupAcks == 1);
    REQUIRE(w->mobile.attached());

    // What is for another mobile is not ours
    w->downlink.groupAssign(UNIT, ASSIGNED + 1, false);
    run(*w, 2 * SECOND);
    REQUIRE(w->mobile.dynamicGroup() == ASSIGNED);
    REQUIRE(w->groupAcks == 1);

    w->downlink.groupAssign(OUR_ISSI, ASSIGNED, true);
    run(*w, 2 * SECOND);
    REQUIRE(w->mobile.dynamicGroup() == 0);
    REQUIRE(w->groupAcks == 2);
}

TEST_CASE("TETRA mobile numbers its messages and acknowledges the cell's",
          "[tetra][mobile]")
{
    auto w = makeWorld();
    w->downlink.setAcknowledged(OUR_ISSI);
    run(*w, 6 * SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::IDLE);

    // Registration and attachment: N(S) 0 then 1, each sent once, and the
    // acknowledgements of the two answers
    REQUIRE(w->numbers == std::vector<uint8_t>{ 0, 1 });
    REQUIRE(w->uplinkMessages == 4);

    // The two answers of the cell came numbered, and were acknowledged
    REQUIRE(w->acks == std::vector<uint8_t>{ 0, 1 });

    // The acknowledgements do not use up the numbers of the mobile
    REQUIRE(w->mobile.sendStatus(UNIT, STATUS));
    run(*w, SECOND);
    REQUIRE(w->statuses.size() == 1);
    REQUIRE(w->numbers.back() == 0);
}

TEST_CASE("TETRA mobile sends again what the cell did not acknowledge",
          "[tetra][mobile]")
{
    auto w = registered();
    const size_t before = w->uplinkMessages;

    // Heard each time, never acknowledged: the same number each time
    w->mute = true;
    REQUIRE(w->mobile.sendStatus(UNIT, STATUS));
    run(*w, 6 * SECOND);
    REQUIRE(w->uplinkMessages == before + SENDINGS);
    REQUIRE(w->statuses.size() == SENDINGS);
    for (size_t i = 0; i < SENDINGS; i++)
        REQUIRE(w->numbers[w->numbers.size() - 1 - i] == w->numbers.back());

    // The next message has the next number
    const uint8_t number = w->numbers.back();
    w->mute = false;
    REQUIRE(w->mobile.sendStatus(UNIT, STATUS));
    run(*w, SECOND);
    REQUIRE(w->uplinkMessages == before + SENDINGS + 1);
    REQUIRE(w->numbers.back() != number);
}

TEST_CASE("TETRA mobile follows the random access parameters of the cell",
          "[tetra][mobile]")
{
    static constexpr uint8_t ALWAYS_WAIT = 0; // IMM: draw a wait each time
    static constexpr uint8_t WAIT = 3;        // WT
    static constexpr uint8_t TWICE = 2;       // Nu
    static constexpr uint8_t THRICE = 3;

    SECTION("from the system information")
    {
        auto w = makeWorld(0);
        w->downlink.setAccess(ALWAYS_WAIT, WAIT, TWICE, false);
        w->deaf = 100;
        run(*w, 8 * SECOND);
        REQUIRE(w->mobile.state() == Mobile::State::REJECTED);
        REQUIRE(w->uplinkMessages == TWICE);
    }

    SECTION("from an access definition")
    {
        auto w = registered();
        const size_t before = w->uplinkMessages;

        w->downlink.accessDefine(ALWAYS_WAIT, WAIT, THRICE, false);
        run(*w, SECOND / 2);
        w->deaf = 100;
        REQUIRE(w->mobile.sendStatus(UNIT, STATUS));

        // Not at once: the first sending waits for its draw
        size_t blocks = 0;
        REQUIRE(w->mobile.pending(blocks, false) == nullptr);
        run(*w, 4 * SECOND);
        REQUIRE(w->uplinkMessages == before + THRICE);
    }
}

TEST_CASE("TETRA mobile keeps the rest of a long message for a granted slot",
          "[tetra][mobile]")
{
    auto w = registered();
    const size_t before = w->uplinkMessages;

    // No slot is granted: the text is not complete, and starts again
    w->grants = false;
    REQUIRE(w->mobile.sendText(UNIT, TEXT));
    run(*w, SECOND);
    REQUIRE(w->texts.empty());
    REQUIRE(w->uplinkMessages > before + 1);

    w->grants = true;
    run(*w, 2 * SECOND);
    REQUIRE(w->texts.size() == 1);
    REQUIRE(w->texts[0] == TEXT);
    REQUIRE(w->mobile.delivery() == Mobile::Delivery::DELIVERED);
}

static size_t count(const struct world &w, const MobileTransmitter::Burst kind)
{
    return static_cast<size_t>(
        std::count(w.kinds.begin(), w.kinds.end(), kind));
}

TEST_CASE("TETRA mobile's bursts go in their slots of the uplink",
          "[tetra][mobile]")
{
    auto w = registered();
    REQUIRE(w->mobile.sendText(UNIT, TEXT));
    run(*w, 2 * SECOND);

    // Three random accesses; the attachment and the text each had their
    // rest in a slot granted
    REQUIRE(count(*w, MobileTransmitter::Burst::CONTROL) == 3);
    REQUIRE(count(*w, MobileTransmitter::Burst::NORMAL) == 2);
    REQUIRE(w->texts.size() == 1);
    REQUIRE(w->mistimed == 0);
}

TEST_CASE("TETRA mobile talks in the slot of its call", "[tetra][mobile]")
{
    using Burst = MobileTransmitter::Burst;
    auto w = registered();

    w->downlink.setup(GROUP, UNIT, true, OTHER_CALL, TRAFFIC_CARRIER, 2, 5);
    run(*w, SECOND);
    w->downlink.txCeased(GROUP, OTHER_CALL);
    run(*w, SECOND);
    REQUIRE(w->tx.talking() == false);

    REQUIRE(w->mobile.ptt(true, GROUP, true));
    run(*w, 3 * SECOND);
    REQUIRE(w->mobile.state() == Mobile::State::TALKING);
    REQUIRE(w->tx.talking());

    // Two speech frames a burst, in order, none in the control frame
    const size_t bursts = count(*w, Burst::TRAFFIC);
    REQUIRE(bursts >= 2 * 17);
    REQUIRE(w->spoken == 2 * bursts);
    REQUIRE(w->speech.size() == bursts);
    for (size_t i = 0; i < w->speech.size(); i++) {
        for (size_t half = 0; half < 2; half++) {
            const std::vector<uint8_t> sent = speechFrame((2 * i) + half);
            REQUIRE(w->speech[i].bfi[half] == false);
            REQUIRE(memcmp(w->speech[i].bits[half], sent.data(), sent.size())
                    == 0);
        }
    }

    // The microphone gives nothing for a while: no burst, the call holds
    w->silent = true;
    run(*w, SECOND);
    REQUIRE(count(*w, Burst::TRAFFIC) <= bursts + 1);
    REQUIRE(w->mobile.state() == Mobile::State::TALKING);
    w->silent = false;

    // The talk ends with a message that steals half a burst
    const size_t before = w->speech.size();
    REQUIRE(w->mobile.ptt(false, GROUP, true));
    run(*w, SECOND);
    REQUIRE(count(*w, Burst::STEALING) == 1);
    REQUIRE(w->tx.talking() == false);
    const struct tetra_call *ceased = last(*w, TETRA_CALL_TX_CEASED);
    REQUIRE(ceased != nullptr);
    REQUIRE(ceased->call_id == OTHER_CALL);
    REQUIRE(w->speech.size() == before + 1);
    REQUIRE(w->speech.back().bfi[0]);
    REQUIRE(w->speech.back().bfi[1] == false);
    REQUIRE(w->mistimed == 0);

    // Its acknowledgement came: nothing is sent again
    const size_t sent = w->kinds.size();
    run(*w, 2 * SECOND);
    REQUIRE(w->kinds.size() == sent);
}
