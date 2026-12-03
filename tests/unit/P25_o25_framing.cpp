/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * o25 modem framing: a P25 transmission is a sequence of data units of
 * different lengths (HDU 99 bytes, LDU 216, TDU 18 ...), each starting with
 * the frame sync and a NID whose DUID gives the length. The demodulator
 * must deliver every unit with its own length, byte-exact, at both
 * decimation phases.
 */

#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <cstring>
#include <vector>
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/modem/DataUnit.hpp"
#include "protocols/P25/modem/Trellis.hpp"

using namespace P25;

struct Unit {
    uint8_t duid;
    std::vector<uint8_t> bytes;
};

static Unit makeUnit(uint32_t &rng, const uint16_t nac, const uint8_t duid)
{
    Unit u;
    u.duid = duid;
    u.bytes.resize(Nid::frameBytes(duid));
    for (auto &b : u.bytes) {
        rng = 0x41C64E6D * rng + 0x3039;
        b = static_cast<uint8_t>(rng >> 16);
    }
    for (size_t i = 0; i < FS_SYNC_BYTES.size(); i++)
        u.bytes[i] = FS_SYNC_BYTES[i];
    uint8_t nid[8];
    Nid::encode(nac, duid, nid);
    Nid::toFrame(nid, u.bytes.data());
    return u;
}

// SAP octet of the PDUs built here: packet data, no second header
static constexpr uint8_t PDU_SAP = 0xC4;

/*
 * A TSDU or a PDU: random bytes, the frame sync and NID, and trellis coded
 * blocks of random octets over them. The first octet of each block is given:
 * the LB flag of a TSBK, the format octet of a PDU header. A PDU gets only
 * its header coded, with the given BTF; its data blocks stay random.
 */
static Unit makeDataUnit(uint32_t &rng, const uint16_t nac, const uint8_t duid,
                         const std::vector<uint8_t> &firstOctets,
                         const size_t btf = 0)
{
    const size_t blocks = (duid == Nid::DUID_PDU) ? (1 + btf) :
                                                    firstOctets.size();

    Unit u;
    u.duid = duid;
    u.bytes.resize(DataUnit::symbols(blocks) / 4);
    for (auto &b : u.bytes) {
        rng = 0x41C64E6D * rng + 0x3039;
        b = static_cast<uint8_t>(rng >> 16);
    }
    for (size_t i = 0; i < FS_SYNC_BYTES.size(); i++)
        u.bytes[i] = FS_SYNC_BYTES[i];
    uint8_t nid[8];
    Nid::encode(nac, duid, nid);
    Nid::toFrame(nid, u.bytes.data());

    for (size_t i = 0; i < firstOctets.size(); i++) {
        uint8_t block[Trellis::DATA_BYTES];
        for (auto &b : block) {
            rng = 0x41C64E6D * rng + 0x3039;
            b = static_cast<uint8_t>(rng >> 16);
        }
        block[0] = firstOctets[i];
        if (duid == Nid::DUID_PDU) {
            block[1] = PDU_SAP;
            block[6] = static_cast<uint8_t>(0x80 | btf);
        }
        DataUnit::writeBlock(u.bytes.data(), i, block);
    }

    return u;
}

static std::vector<int16_t> transmit(const std::vector<Unit> &units)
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
        mod.sendFrame(u.bytes.data(), u.bytes.size());
    mod.sendPreamble(); // drain the filter delay
    mod.stop();
    return wire;
}

/*
 * Demodulate a stream, counting the samples where the lock was lost between
 * the first lock and the last unit expected.
 */
static std::vector<Unit> receive(const std::vector<int16_t> &wire,
                                 const size_t decimationPhase,
                                 const size_t expected, size_t &unlocked)
{
    Demodulator dem;
    dem.init();
    std::vector<Unit> rx;
    bool locked = false;
    unlocked = 0;

    for (size_t i = decimationPhase; i < wire.size(); i += 2) {
        if (dem.sample(wire[i], false)) {
            Unit u;
            u.duid = dem.getDuid();
            dem.getFrame(); // consumes the unit
            const uint8_t *raw = dem.getRawUnit();
            u.bytes.assign(raw, raw + dem.getFrameLength());
            rx.push_back(u);
        }

        locked = locked || dem.isLocked();
        if (locked && (rx.size() < expected) && (dem.isLocked() == false))
            unlocked += 1;
    }

    return rx;
}

static void checkUnits(const std::vector<Unit> &rx,
                       const std::vector<Unit> &expected)
{
    REQUIRE(rx.size() == expected.size());
    for (size_t i = 0; i < expected.size(); i++) {
        INFO("unit " << i << " duid " << (int)expected[i].duid);
        CHECK(rx[i].duid == expected[i].duid);
        CHECK(rx[i].bytes == expected[i].bytes);
    }
}

static void runFraming(const size_t decimationPhase)
{
    constexpr uint16_t NAC = 0x293;
    uint32_t rng = 0x5EED1234;

    std::vector<Unit> tx;
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_HDU));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_LDU1));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_LDU2));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_LDU1));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_LDU2));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_TDU));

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
    for (const auto &u : tx)
        mod.sendFrame(u.bytes.data(), u.bytes.size());
    mod.sendPreamble(); // drain the filter delay
    mod.stop();

    Demodulator dem;
    dem.init();
    std::vector<Unit> rx;
    for (size_t i = decimationPhase; i < wire.size(); i += 2) {
        if (dem.sample(wire[i], false)) {
            Unit u;
            u.duid = dem.getDuid();
            CHECK(dem.getNac() == NAC);
            dem.getFrame(); // consumes the unit
            const uint8_t *raw = dem.getRawUnit();
            u.bytes.assign(raw, raw + dem.getFrameLength());
            rx.push_back(u);
        }
    }

    INFO("decimation phase " << decimationPhase << ": " << rx.size()
                             << " units received of " << tx.size());
    REQUIRE(rx.size() == tx.size());
    for (size_t i = 0; i < tx.size(); i++) {
        INFO("unit " << i << " duid " << (int)tx[i].duid);
        CHECK(rx[i].duid == tx[i].duid);
        REQUIRE(rx[i].bytes.size() == tx[i].bytes.size());
        size_t bad = 0;
        for (size_t b = 0; b < tx[i].bytes.size(); b++)
            bad += (rx[i].bytes[b] != tx[i].bytes[b]);
        CHECK(bad == 0);
    }
}

TEST_CASE("o25 framing: HDU, LDUs and TDU, centres on-sample",
          "[p25][o25][framing]")
{
    runFraming(1);
}

TEST_CASE("o25 framing: HDU, LDUs and TDU, centres half a sample off",
          "[p25][o25][framing]")
{
    runFraming(0);
}

TEST_CASE("o25 framing: a unit with an undecodable NID drops the lock, the "
          "next unit is caught",
          "[p25][o25][framing]")
{
    constexpr uint16_t NAC = 0x125;
    uint32_t rng = 0xABCDEF01;

    Unit good1 = makeUnit(rng, NAC, Nid::DUID_LDU1);
    Unit bad = makeUnit(rng, NAC, Nid::DUID_LDU2);
    Unit good2 = makeUnit(rng, NAC, Nid::DUID_LDU1);

    // Destroy the NID of the middle unit: 20 bit errors, beyond BCH reach.
    for (int i = 0; i < 20; i++) {
        unsigned bit = 48 + (i * 3) + ((i * 3) >= 22 ? 2 : 0);
        bad.bytes[bit / 8] ^= 0x80 >> (bit % 8);
    }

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
    mod.sendFrame(good1.bytes.data(), good1.bytes.size());
    mod.sendFrame(bad.bytes.data(), bad.bytes.size());
    mod.sendFrame(good2.bytes.data(), good2.bytes.size());
    mod.sendPreamble();
    mod.stop();

    Demodulator dem;
    dem.init();
    std::vector<Unit> rx;
    for (size_t i = 1; i < wire.size(); i += 2) {
        if (dem.sample(wire[i], false)) {
            Unit u;
            u.duid = dem.getDuid();
            dem.getFrame(); // consumes the unit
            const uint8_t *raw = dem.getRawUnit();
            u.bytes.assign(raw, raw + dem.getFrameLength());
            rx.push_back(u);
        }
    }

    REQUIRE(rx.size() == 2);
    CHECK(rx[0].bytes == good1.bytes);
    CHECK(rx[1].bytes == good2.bytes);
}

TEST_CASE("o25 framing: TSDUs and PDUs inside a call keep the lock",
          "[p25][o25][framing]")
{
    constexpr uint16_t NAC = 0x293;
    constexpr uint8_t TSBK = 0x00;      // more blocks follow
    constexpr uint8_t TSBK_LAST = 0x80; // LB set
    constexpr uint8_t PDU_HEADER = 0x15;
    uint32_t rng = 0x7A5B0001;

    std::vector<Unit> tx;
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_HDU));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_LDU1));
    tx.push_back(makeDataUnit(rng, NAC, Nid::DUID_TSDU, { TSBK_LAST }));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_LDU2));
    tx.push_back(
        makeDataUnit(rng, NAC, Nid::DUID_TSDU, { TSBK, TSBK, TSBK_LAST }));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_LDU1));
    tx.push_back(makeDataUnit(rng, NAC, Nid::DUID_TSDU, { TSBK, TSBK_LAST }));
    tx.push_back(makeDataUnit(rng, NAC, Nid::DUID_PDU, { PDU_HEADER }, 3));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_LDU2));
    tx.push_back(makeUnit(rng, NAC, Nid::DUID_TDU));

    // One to three TSBKs: 45, 72 and 90 bytes; a header and 3 blocks: 117
    CHECK(tx[2].bytes.size() == 45);
    CHECK(tx[4].bytes.size() == 90);
    CHECK(tx[6].bytes.size() == 72);
    CHECK(tx[7].bytes.size() == 117);

    const std::vector<int16_t> wire = transmit(tx);
    for (size_t phase = 0; phase < 2; phase++) {
        INFO("decimation phase " << phase);
        size_t unlocked;
        std::vector<Unit> rx = receive(wire, phase, tx.size(), unlocked);
        CHECK(unlocked == 0);
        checkUnits(rx, tx);
    }
}

TEST_CASE("o25 framing: a PDU longer than a frame is received whole, the lock kept",
          "[p25][o25][framing]")
{
    constexpr uint16_t NAC = 0x293;
    constexpr uint8_t PDU_HEADER = 0x15;
    constexpr size_t LONG_BTF = 20;
    uint32_t rng = 0x7A5B0002;

    Unit ldu1 = makeUnit(rng, NAC, Nid::DUID_LDU1);
    Unit pdu = makeDataUnit(rng, NAC, Nid::DUID_PDU, { PDU_HEADER }, LONG_BTF);
    Unit ldu2 = makeUnit(rng, NAC, Nid::DUID_LDU2);
    Unit tdu = makeUnit(rng, NAC, Nid::DUID_TDU);
    REQUIRE(pdu.bytes.size() > FRAME_BYTES);

    const std::vector<int16_t> wire = transmit({ ldu1, pdu, ldu2, tdu });
    size_t unlocked;
    std::vector<Unit> rx = receive(wire, 1, 4, unlocked);
    CHECK(unlocked == 0);
    checkUnits(rx, { ldu1, pdu, ldu2, tdu });
}

TEST_CASE("o25 framing: PDUs that are not stored are skipped, the lock kept",
          "[p25][o25][framing]")
{
    constexpr uint16_t NAC = 0x293;
    constexpr uint8_t CONFIRMED = 0x56;
    constexpr uint8_t UNCONFIRMED = 0x15;
    constexpr size_t OVERSIZE_BTF = 100;
    uint32_t rng = 0x7A5B0004;

    Unit ldu1 = makeUnit(rng, NAC, Nid::DUID_LDU1);
    Unit conf = makeDataUnit(rng, NAC, Nid::DUID_PDU, { CONFIRMED }, 3);
    Unit ldu2 = makeUnit(rng, NAC, Nid::DUID_LDU2);
    Unit huge = makeDataUnit(rng, NAC, Nid::DUID_PDU, { UNCONFIRMED },
                             OVERSIZE_BTF);
    Unit tdu = makeUnit(rng, NAC, Nid::DUID_TDU);

    const std::vector<int16_t> wire = transmit({ ldu1, conf, ldu2, huge, tdu });
    for (size_t phase = 0; phase < 2; phase++) {
        INFO("decimation phase " << phase);
        size_t unlocked;
        std::vector<Unit> rx = receive(wire, phase, 3, unlocked);
        CHECK(unlocked == 0);
        checkUnits(rx, { ldu1, ldu2, tdu });
    }
}

TEST_CASE("o25 framing: a damaged TSBK drops the lock, the next unit is caught",
          "[p25][o25][framing]")
{
    constexpr uint16_t NAC = 0x293;
    uint32_t rng = 0x7A5B0003;

    Unit ldu1 = makeUnit(rng, NAC, Nid::DUID_LDU1);
    Unit tsdu = makeDataUnit(rng, NAC, Nid::DUID_TSDU, { 0x80 });
    Unit ldu2 = makeUnit(rng, NAC, Nid::DUID_LDU2);

    // Every other bit of the TSBK inverted: beyond the trellis code.
    for (unsigned bit = 114; bit < 300; bit += 2)
        tsdu.bytes[bit / 8] ^= 0x80 >> (bit % 8);

    const std::vector<int16_t> wire = transmit({ ldu1, tsdu, ldu2 });
    size_t unlocked;
    std::vector<Unit> rx = receive(wire, 1, 2, unlocked);
    checkUnits(rx, { ldu1, ldu2 });
}
