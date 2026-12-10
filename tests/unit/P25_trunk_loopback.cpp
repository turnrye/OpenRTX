/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * A synthetic control channel end to end: signalling blocks built from
 * field values, put into TSDUs, modulated, demodulated and handed to the
 * trunk tracker the way OpMode_P25 does.
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <vector>

#include "protocols/P25/TrunkTracker.hpp"
#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/modem/Trellis.hpp"
#include "P25_trunk_fixtures.hpp"

using namespace P25;
using namespace P25Fixture;

/// Modulator samples per demodulator sample: 48 kHz to 24 kHz.
static constexpr size_t DECIMATION = 2;

/**
 * Build a TSDU of one to three blocks, the last one flagged.
 */
static std::vector<uint8_t> tsdu(const std::vector<Block> &blocks)
{
    std::vector<uint8_t> unit(DataUnit::symbols(blocks.size()) / 4, 0);
    for (size_t i = 0; i < FS_SYNC_BYTES.size(); i++)
        unit[i] = FS_SYNC_BYTES[i];

    uint8_t nid[Nid::BYTES];
    Nid::encode(NAC, Nid::DUID_TSDU, nid);
    Nid::toFrame(nid, unit.data());

    for (size_t i = 0; i < blocks.size(); i++) {
        Block b = blocks[i];
        b[0] &= 0x7F;
        if (i == (blocks.size() - 1))
            b[0] |= 0x80;
        DataUnit::writeBlock(unit.data(), i, b.data());
    }

    return unit;
}

static std::vector<int16_t>
transmit(const std::vector<std::vector<uint8_t>> &units)
{
    std::vector<int16_t> wire;
    Modulator mod;
    mod.init();
    mod.setSampleSink(
        [](const int16_t *samples, size_t count, void *context) {
            auto &out = *static_cast<std::vector<int16_t> *>(context);
            out.insert(out.end(), samples, samples + count);
        },
        &wire);
    REQUIRE(mod.start());
    mod.sendPreamble();
    for (const auto &u : units)
        mod.sendFrame(u.data(), u.size());
    mod.sendPreamble();
    mod.stop();
    return wire;
}

/**
 * Demodulate and hand every TSDU block to the tracker, as OpMode_P25 does.
 *
 * @return the TSDUs received.
 */
static size_t receive(const std::vector<int16_t> &wire, TrunkTracker &tt)
{
    Demodulator dem;
    dem.init();
    size_t units = 0;

    for (size_t i = 0; i < wire.size(); i += DECIMATION) {
        if (dem.sample(wire[i], false) == false)
            continue;

        dem.getFrame();
        if (dem.getDuid() != Nid::DUID_TSDU)
            continue;

        units += 1;
        const uint8_t *unit = dem.getRawUnit();
        for (size_t b = 0; b < DataUnit::MAX_TSBK; b++) {
            if ((DataUnit::symbols(b + 1) / 4) > dem.getFrameLength())
                break;

            uint8_t octets[Trellis::DATA_BYTES];
            REQUIRE(DataUnit::readBlock(unit, b, octets));
            tt.controlBlock(octets, dem.getNac(), i / DECIMATION);
            if (DataUnit::lastBlock(octets))
                break;
        }
    }

    return units;
}

TEST_CASE("P25 synthetic control channel decodes end to end", "[p25][trunking]")
{
    // One cycle of a site's broadcasts, then a call: the grant three times
    // and two updates, in single and multi-block TSDUs.
    const std::vector<std::vector<Block>> plan = {
        { identifier() },
        { networkStatus(), rfssStatus() },
        { secondary(), sync(), identifier(2, 450000000) },
        { groupGrant(VC_A, TG_A, UNIT_A) },
        { groupGrant(VC_A, TG_A, UNIT_A) },
        { groupGrant(VC_A, TG_A, UNIT_A) },
        { groupUpdate(VC_A, TG_A, VC_A, TG_A) },
        { groupUpdate(VC_A, TG_A, VC_B, TG_B), networkStatus() },
    };

    std::vector<std::vector<uint8_t>> units;
    size_t blocks = 0;
    for (const auto &u : plan) {
        units.push_back(tsdu(u));
        blocks += u.size();
    }

    TrunkTracker tt;
    const size_t received = receive(transmit(units), tt);

    // Every block of every unit
    REQUIRE(received == units.size());
    REQUIRE(tt.counters().blocks == blocks);
    REQUIRE(tt.counters().decoded == blocks);
    REQUIRE(tt.counters().grants == 6);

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
    REQUIRE(s.time.valid);
    REQUIRE(tt.plan().count() == 2);

    REQUIRE(tt.lastGrant().target == TG_B);
    REQUIRE(tt.lastGrant().frequency == frequency(VC_B));
}
