/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>

#include "protocols/P25/LinkControl.hpp"
#include "protocols/P25/TrunkTracker.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "P25_trunk_fixtures.hpp"

using namespace P25;
using namespace P25Fixture;

using State = TrunkTracker::State;
using Policy = TrunkTracker::Policy;

/// Our made-up unit ID.
static constexpr uint32_t OUR_UNIT = 1003;

/// A TDMA identifier, its channels not followable.
static constexpr uint8_t TDMA_IDEN = 2;

/**
 * A tracker following the made-up site from its control channel, the
 * channel plan learned.
 */
static void start(TrunkTracker &tt, const Policy policy)
{
    TrunkTracker::Config cfg = {};
    cfg.control = frequency(CC);
    cfg.talkgroup = TG_A;
    cfg.unit = OUR_UNIT;
    cfg.policy = policy;
    cfg.follow = true;
    tt.configure(cfg);

    tt.controlBlock(identifier().data(), NAC, 0);
    Block tdma = identifier(TDMA_IDEN);
    tdma[0] = 0x80 | Tsbk::IDEN_UP_TDMA;
    tt.controlBlock(tdma.data(), NAC, 0);
}

static void cc(TrunkTracker &tt, const Block &b, const uint32_t now)
{
    tt.controlBlock(b.data(), NAC, now);
}

/**
 * Take the pending retune.
 *
 * @return the frequency asked for, 0 for none.
 */
static freq_t retuned(TrunkTracker &tt)
{
    freq_t f = 0;
    if (tt.retune(f) == false)
        return 0;

    return f;
}

static void lc(TrunkTracker &tt, const std::array<uint8_t, 9> &w,
               const uint32_t now)
{
    LinkControl l;
    REQUIRE(l.decode(w.data()));
    tt.linkControl(l, now);
}

static std::array<uint8_t, 9> groupVoice(const uint16_t group)
{
    return { LinkControl::GRP_V_CH_USR,   0, CLEAR, 0,   0,
             static_cast<uint8_t>(group), 0, 0x03,  0xE9 };
}

static std::array<uint8_t, 9> termination()
{
    return { LinkControl::CALL_TERM, 0, 0, 0, 0, 0, 0, 0, 0 };
}

static std::array<uint8_t, 9> groupUpdate(const uint16_t channel,
                                          const uint16_t group)
{
    return { LinkControl::GRP_V_CH_UPDT,
             static_cast<uint8_t>(channel >> 8),
             static_cast<uint8_t>(channel & 0xFF),
             0,
             static_cast<uint8_t>(group),
             static_cast<uint8_t>(channel >> 8),
             static_cast<uint8_t>(channel & 0xFF),
             0,
             static_cast<uint8_t>(group) };
}

TEST_CASE("P25 trunk tracker follows a grant and stays through the hang",
          "[p25][trunking]")
{
    TrunkTracker tt;
    start(tt, Policy::MONITOR);
    REQUIRE(tt.state() == State::CONTROL);
    REQUIRE(retuned(tt) == 0);

    cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 100);
    REQUIRE(tt.state() == State::VOICE_WAIT);
    REQUIRE(retuned(tt) == frequency(VC_A));
    REQUIRE(retuned(tt) == 0);
    REQUIRE(tt.call().target == TG_B);
    REQUIRE(tt.call().source == UNIT_A);
    REQUIRE(tt.clearTrusted());

    tt.voiceUnit(Nid::DUID_LDU1, 300);
    REQUIRE(tt.state() == State::VOICE);
    lc(tt, groupVoice(TG_B), 300);
    tt.voiceUnit(Nid::DUID_LDU2, 480);

    // The end of the over: the hang keeps the channel
    tt.voiceUnit(Nid::DUID_TDULC, 660);
    lc(tt, groupVoice(TG_B), 660);
    tt.tick(700);
    REQUIRE(tt.state() == State::VOICE);
    REQUIRE(tt.clearTrusted() == false);
    REQUIRE(retuned(tt) == 0);

    // Terminators keep the channel up past the loss timeout
    for (uint32_t t = 800; t < 2500; t += 100) {
        tt.voiceUnit(Nid::DUID_TDULC, t);
        tt.tick(t);
    }
    REQUIRE(tt.state() == State::VOICE);

    // Call termination: back to the control channel
    lc(tt, termination(), 2500);
    REQUIRE(tt.state() == State::CONTROL);
    REQUIRE(retuned(tt) == frequency(CC));
    REQUIRE(tt.counters().follows == 1);
    REQUIRE(tt.counters().acquired == 1);
    REQUIRE(tt.counters().terminated == 1);

    // Updates of the call just ended are stale, a fresh grant is not
    cc(tt, P25Fixture::groupUpdate(VC_A, TG_B, VC_A, TG_B), 2600);
    REQUIRE(tt.state() == State::CONTROL);
    cc(tt, groupGrant(VC_A, TG_B, UNIT_B), 2700);
    REQUIRE(tt.state() == State::VOICE_WAIT);
    REQUIRE(retuned(tt) == frequency(VC_A));
}

TEST_CASE("P25 trunk tracker leaves out what it should not follow",
          "[p25][trunking]")
{
    TrunkTracker tt;
    start(tt, Policy::MONITOR);

    SECTION("Encrypted grant")
    {
        cc(tt, groupGrant(VC_A, TG_B, UNIT_A, ENCRYPTED), 100);
        REQUIRE(tt.state() == State::CONTROL);
        REQUIRE(tt.counters().encrypted == 1);

        // Its updates neither: they do not tell, its grant did
        cc(tt, P25Fixture::groupUpdate(VC_A, TG_B, VC_A, TG_B), 200);
        REQUIRE(tt.state() == State::CONTROL);
        REQUIRE(retuned(tt) == 0);
    }

    SECTION("TDMA or unknown channel")
    {
        const uint16_t tdma = (TDMA_IDEN << 12) | 0x010;
        cc(tt, groupGrant(tdma, TG_B, UNIT_A), 100);
        cc(tt, groupGrant(0x7010, TG_B, UNIT_A), 100);
        REQUIRE(tt.state() == State::CONTROL);
        REQUIRE(tt.counters().unplanned == 2);
        REQUIRE(retuned(tt) == 0);
    }

    SECTION("Not following")
    {
        TrunkTracker::Config cfg = {};
        cfg.control = frequency(CC);
        cfg.policy = Policy::MONITOR;
        cfg.follow = false;
        tt.configure(cfg);
        cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 100);
        REQUIRE(tt.state() == State::CONTROL);
        REQUIRE(tt.counters().grants == 1);
    }

    SECTION("Encrypted voice on the channel")
    {
        cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 100);
        REQUIRE(retuned(tt) == frequency(VC_A));
        tt.voiceUnit(Nid::DUID_HDU, 200);
        tt.voiceEncrypted(200);
        REQUIRE(tt.state() == State::CONTROL);
        REQUIRE(retuned(tt) == frequency(CC));

        // Left out while it is granted
        cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 300);
        REQUIRE(tt.state() == State::CONTROL);
    }
}

TEST_CASE("P25 trunk tracker gives up a channel that does not come up",
          "[p25][trunking]")
{
    TrunkTracker tt;
    start(tt, Policy::NORMAL);

    cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 1000);
    REQUIRE(retuned(tt) == frequency(VC_A));
    tt.tick(1500);
    REQUIRE(tt.state() == State::VOICE_WAIT);
    tt.tick(1750);
    REQUIRE(tt.state() == State::CONTROL);
    REQUIRE(retuned(tt) == frequency(CC));
    REQUIRE(tt.counters().timeouts == 1);

    // Left out for as long as it is granted
    for (uint32_t t = 2000; t < 6000; t += 1000) {
        cc(tt, P25Fixture::groupUpdate(VC_A, TG_B, VC_A, TG_B), t);
        REQUIRE(tt.state() == State::CONTROL);
    }

    // Granted again after a pause: followed
    cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 9000);
    REQUIRE(tt.state() == State::VOICE_WAIT);

    // A channel gone silent loses its call
    tt.voiceUnit(Nid::DUID_LDU1, 9200);
    tt.tick(10100);
    REQUIRE(tt.state() == State::VOICE);
    tt.tick(10200);
    REQUIRE(tt.state() == State::CONTROL);
    REQUIRE(tt.counters().lost == 1);
}

TEST_CASE("P25 trunk tracker enters a call late from a grant update",
          "[p25][trunking]")
{
    TrunkTracker tt;
    start(tt, Policy::NORMAL);

    cc(tt, P25Fixture::groupUpdate(VC_B, TG_B, VC_B, TG_B), 100);
    REQUIRE(tt.state() == State::VOICE_WAIT);
    REQUIRE(retuned(tt) == frequency(VC_B));
    REQUIRE(tt.call().target == TG_B);
    REQUIRE(tt.call().source == 0);

    // An update does not tell whether the call is clear
    REQUIRE(tt.clearTrusted() == false);
}

TEST_CASE("P25 trunk tracker follows by the squelch policy", "[p25][trunking]")
{
    SECTION("Selective: the selected talkgroup and calls to us only")
    {
        TrunkTracker tt;
        start(tt, Policy::SELECTIVE);
        cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 100);
        cc(tt, unitGrant(VC_A, UNIT_B, UNIT_A), 100);
        REQUIRE(tt.state() == State::CONTROL);

        cc(tt, unitGrant(VC_B, OUR_UNIT, UNIT_A), 200);
        REQUIRE(tt.state() == State::VOICE_WAIT);
        REQUIRE(retuned(tt) == frequency(VC_B));
        REQUIRE(tt.call().group == false);

        // Another talkgroup takes the channel: not ours, back
        tt.voiceUnit(Nid::DUID_LDU1, 300);
        lc(tt, groupVoice(TG_B), 300);
        REQUIRE(tt.state() == State::CONTROL);
        REQUIRE(retuned(tt) == frequency(CC));

        cc(tt, groupGrant(VC_A, TG_A, UNIT_A), 400);
        REQUIRE(retuned(tt) == frequency(VC_A));

        // The selected talkgroup stays through the hang
        tt.voiceUnit(Nid::DUID_LDU1, 500);
        tt.voiceUnit(Nid::DUID_TDU, 600);
        REQUIRE(tt.state() == State::VOICE);
    }

    SECTION("Normal: another talkgroup is left between the overs")
    {
        TrunkTracker tt;
        start(tt, Policy::NORMAL);
        cc(tt, unitGrant(VC_A, UNIT_B, UNIT_A), 100);
        REQUIRE(tt.state() == State::CONTROL);

        cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 200);
        REQUIRE(retuned(tt) == frequency(VC_A));

        // Terminators of the hang before the voice do not end an over
        tt.voiceUnit(Nid::DUID_TDULC, 300);
        REQUIRE(tt.state() == State::VOICE);

        tt.voiceUnit(Nid::DUID_LDU1, 400);
        tt.voiceUnit(Nid::DUID_TDULC, 600);
        REQUIRE(tt.state() == State::CONTROL);
        REQUIRE(retuned(tt) == frequency(CC));
        REQUIRE(tt.counters().overs == 1);

        // Its next over has a fresh grant
        cc(tt, P25Fixture::groupUpdate(VC_A, TG_B, VC_A, TG_B), 700);
        REQUIRE(tt.state() == State::CONTROL);
        cc(tt, groupGrant(VC_A, TG_B, UNIT_B), 900);
        REQUIRE(tt.state() == State::VOICE_WAIT);
    }

    SECTION("Normal: the selected talkgroup pre-empts at once")
    {
        TrunkTracker tt;
        start(tt, Policy::NORMAL);
        cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 100);
        REQUIRE(retuned(tt) == frequency(VC_A));
        tt.voiceUnit(Nid::DUID_LDU1, 200);

        lc(tt, groupUpdate(VC_A, TG_B), 300);
        REQUIRE(tt.state() == State::VOICE);
        lc(tt, groupUpdate(VC_B, TG_A), 400);
        REQUIRE(tt.state() == State::VOICE_WAIT);
        REQUIRE(retuned(tt) == frequency(VC_B));
        REQUIRE(tt.call().target == TG_A);
        REQUIRE(tt.counters().preempted == 1);

        // The selected talkgroup is not left between overs
        tt.voiceUnit(Nid::DUID_LDU1, 500);
        tt.voiceUnit(Nid::DUID_TDULC, 700);
        REQUIRE(tt.state() == State::VOICE);
    }

    SECTION("Monitor: no pre-emption")
    {
        TrunkTracker tt;
        start(tt, Policy::MONITOR);
        cc(tt, unitGrant(VC_A, UNIT_B, UNIT_A), 100);
        REQUIRE(retuned(tt) == frequency(VC_A));
        tt.voiceUnit(Nid::DUID_LDU1, 200);
        lc(tt, groupUpdate(VC_B, TG_A), 300);
        tt.voiceUnit(Nid::DUID_TDULC, 400);
        REQUIRE(tt.state() == State::VOICE);
        REQUIRE(tt.counters().preempted == 0);
    }
}

TEST_CASE("P25 trunk tracker goes back when following stops", "[p25][trunking]")
{
    TrunkTracker tt;
    start(tt, Policy::MONITOR);
    cc(tt, groupGrant(VC_A, TG_B, UNIT_A), 100);
    REQUIRE(retuned(tt) == frequency(VC_A));

    TrunkTracker::Config cfg = {};
    cfg.control = frequency(CC);
    cfg.policy = Policy::MONITOR;
    cfg.follow = false;
    tt.configure(cfg);
    REQUIRE(tt.state() == State::CONTROL);
    REQUIRE(retuned(tt) == frequency(CC));

    // Another control channel is another site: everything is forgotten
    cfg.control = frequency(ALT);
    tt.configure(cfg);
    REQUIRE(tt.plan().count() == 0);
    REQUIRE(tt.counters().grants == 0);
}
