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

#include <algorithm>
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

/**
 * Demodulate a wire and count the TSDUs with a given NAC.
 *
 * @param dem: demodulator, already started.
 * @param wire: modulator samples.
 * @param nac: NAC of the units counted.
 * @return the TSDUs received with that NAC.
 */
static size_t countUnits(Demodulator &dem, const std::vector<int16_t> &wire,
                         const uint16_t nac)
{
    size_t units = 0;

    for (size_t i = 0; i < wire.size(); i += DECIMATION) {
        if (dem.sample(wire[i], false) == false)
            continue;

        dem.getFrame();
        if ((dem.getDuid() == Nid::DUID_TSDU) && (dem.getNac() == nac))
            units += 1;
    }

    return units;
}

/**
 * Scale a wire and shift it, as another channel comes out of the receiver
 * at another level and with another carrier offset.
 *
 * @param wire: modulator samples.
 * @param num: gain numerator.
 * @param den: gain denominator.
 * @param offset: DC offset added.
 * @return the wire received.
 */
static std::vector<int16_t> received(const std::vector<int16_t> &wire,
                                     const int32_t num, const int32_t den,
                                     const int32_t offset)
{
    std::vector<int16_t> out;
    out.reserve(wire.size());
    for (const int16_t s : wire) {
        int32_t v = ((s * num) / den) + offset;
        v = std::max<int32_t>(INT16_MIN, std::min<int32_t>(INT16_MAX, v));
        out.push_back(static_cast<int16_t>(v));
    }

    return out;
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

TEST_CASE("P25 demodulator reset on a retune locks on the new channel",
          "[p25][trunking]")
{
    // The control channel, strong and off frequency, cut in the middle of
    // a unit as the radio retunes to a voice channel, weaker and on
    // frequency.
    std::vector<std::vector<uint8_t>> ccUnits;
    for (size_t i = 0; i < 6; i++)
        ccUnits.push_back(tsdu({ identifier(), networkStatus() }));

    std::vector<std::vector<uint8_t>> vcUnits;
    for (size_t i = 0; i < 6; i++)
        vcUnits.push_back(tsdu({ groupGrant(VC_A, TG_A, UNIT_A) }));

    std::vector<int16_t> cc = received(transmit(ccUnits), 3, 2, 6000);
    cc.resize(cc.size() - (cc.size() / 3));
    const std::vector<int16_t> vc = received(transmit(vcUnits), 1, 6, 0);

    Demodulator dem;
    dem.init();
    REQUIRE(countUnits(dem, cc, NAC) > 0);
    REQUIRE(dem.isLocked());

    // What OpMode_P25 does on a retune: the voice channel is received from
    // a demodulator that forgot the control channel
    dem.reset();
    REQUIRE(dem.isLocked() == false);
    REQUIRE(countUnits(dem, vc, NAC) == vcUnits.size());
}

TEST_CASE("P25 demodulator takes receive sessions one after another",
          "[p25][trunking]")
{
    // Calls on one channel with gaps of silence and of another, stronger
    // and off frequency signal between them, as a receiver left running
    // hears them: each call is received in full.
    std::vector<std::vector<uint8_t>> units;
    for (size_t i = 0; i < 6; i++)
        units.push_back(tsdu({ groupGrant(VC_A, TG_A, UNIT_A) }));

    const std::vector<int16_t> call = received(transmit(units), 1, 6, 0);
    std::vector<int16_t> other = received(transmit(units), 3, 2, 6000);
    other.resize(other.size() / 2);
    const std::vector<int16_t> silence(48000, 0);

    Demodulator dem;
    dem.init();
    for (size_t session = 0; session < 4; session++) {
        REQUIRE(countUnits(dem, call, NAC) == units.size());
        countUnits(dem, ((session % 2) != 0) ? other : silence, NAC);
    }
}
