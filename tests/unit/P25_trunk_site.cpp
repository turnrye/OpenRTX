/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

#include "protocols/P25/TrunkTracker.hpp"
#include "P25_trunk_fixtures.hpp"

using namespace P25;
using namespace P25Fixture;

TEST_CASE("P25 trunk tracker learns the site from a control channel",
          "[p25][trunking]")
{
    TrunkTracker tt;
    REQUIRE(tt.site().networkKnown == 0);
    REQUIRE(tt.site().siteKnown == 0);

    const Block seq[] = {
        identifier(), networkStatus(), rfssStatus(), secondary(), sync(),
    };
    uint32_t now = 0;
    for (const Block &b : seq) {
        tt.controlBlock(b.data(), NAC, now);
        now += 25;
    }

    const SiteInfo &s = tt.site();
    REQUIRE(s.networkKnown == 1);
    REQUIRE(s.siteKnown == 1);
    REQUIRE(s.wacn == WACN);
    REQUIRE(s.sysId == SYS_ID);
    REQUIRE(s.nac == NAC);
    REQUIRE(s.rfss == RFSS);
    REQUIRE(s.site == SITE);
    REQUIRE(s.channel == CC);
    REQUIRE(s.alternateCount == 1);
    REQUIRE(s.alternates[0] == ALT);
    REQUIRE(s.time.valid);
    REQUIRE(s.time.year == 2026);
    REQUIRE(s.time.hour == 3);
    REQUIRE(s.time.minute == 4);
    REQUIRE(s.time.second == 5);

    REQUIRE(tt.plan().count() == 1);
    REQUIRE(tt.counters().blocks == 5);
    REQUIRE(tt.counters().decoded == 5);
    REQUIRE(tt.counters().grants == 0);
    REQUIRE(tt.counters().syncs == 1);

    // The alternate repeated is kept once
    tt.controlBlock(secondary().data(), NAC, now);
    REQUIRE(tt.site().alternateCount == 1);
}

TEST_CASE("P25 trunk tracker notes grants with their frequency",
          "[p25][trunking]")
{
    TrunkTracker tt;

    // A grant before the channel plan has no frequency yet
    tt.controlBlock(groupGrant(VC_A, TG_A, UNIT_A).data(), NAC, 0);
    REQUIRE(tt.counters().grants == 1);
    REQUIRE(tt.lastGrant().frequency == 0);
    REQUIRE(tt.lastGrant().target == TG_A);
    REQUIRE(tt.lastGrant().source == UNIT_A);
    REQUIRE(tt.lastGrant().group);

    tt.controlBlock(identifier().data(), NAC, 10);
    tt.controlBlock(groupGrant(VC_A, TG_A, UNIT_A).data(), NAC, 20);
    REQUIRE(tt.lastGrant().frequency == frequency(VC_A));
    REQUIRE(tt.lastGrant().options.encrypted == 0);

    tt.controlBlock(unitGrant(VC_B, UNIT_B, UNIT_A).data(), NAC, 30);
    REQUIRE(tt.lastGrant().group == false);
    REQUIRE(tt.lastGrant().target == UNIT_B);
    REQUIRE(tt.lastGrant().frequency == frequency(VC_B));

    // An update with two calls counts both, the last one kept
    tt.controlBlock(groupUpdate(VC_A, TG_A, VC_B, TG_B).data(), NAC, 40);
    REQUIRE(tt.counters().grants == 5);
    REQUIRE(tt.lastGrant().target == TG_B);
    REQUIRE(tt.lastGrant().source == 0);

    // Other manufacturers' blocks are counted, not decoded
    Block moto = groupGrant(VC_A, TG_A, UNIT_A);
    moto[1] = 0x90;
    tt.controlBlock(moto.data(), NAC, 50);
    REQUIRE(tt.counters().blocks == 6);
    REQUIRE(tt.counters().decoded == 5);

    tt.reset();
    REQUIRE(tt.counters().blocks == 0);
    REQUIRE(tt.plan().count() == 0);
}
