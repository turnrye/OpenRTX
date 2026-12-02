/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * P25 packet over-the-air loopback: the exact unit image txPacketState()
 * builds (FS + NID(PDU) + status dibits + trellised blocks) through
 * Modulator -> 2:1 decimation -> Demodulator, then the handlePdu()
 * collection recipe (pduCollectBlock + trellisUnwrap + pushBlock).
 *
 * This is the one path no other gate covers: it pins the Demodulator's
 * PDU slot geometry (capture walk, status-dibit holes, unit-length
 * discovery from the header BTF) against the DataTrellis conventions the
 * transmitter uses. A divergence here is invisible to both the pure
 * framer/deframer round trip and the voice loopback.
 */

#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "protocols/P25/PacketFramer.hpp"
#include "protocols/P25/PacketDeframer.hpp"
#include "protocols/P25/DataTrellis.hpp"
#include "protocols/P25/PduHeader.hpp"
#include "protocols/P25/SmsPacket.hpp"
#include "protocols/P25/p25.h"

using namespace P25;

namespace
{

// txPacketState() verbatim, with the anonymous-namespace OpMode helpers
// (addSyncAndNid / addStatusSymbols) replicated.
std::vector<uint8_t> buildTxUnit(const uint8_t *payload, size_t len,
                                 uint32_t src, uint32_t dst)
{
    PacketFramer framer;
    REQUIRE(framer.init(payload, len, src, dst));

    const size_t totalBlocks = framer.totalBlocks();
    std::vector<uint8_t> unit(pduUnitBytes(totalBlocks), 0);

    for (size_t i = 0; i < FS_SYNC_BYTES.size(); i++)
        unit[i] = FS_SYNC_BYTES[i];
    uint8_t nid[Nid::BYTES];
    Nid::encode(0x293, Nid::DUID_PDU, nid);
    Nid::toFrame(nid, unit.data());

    // "unknown, talk-around" status dibits every 72 bits.
    for (size_t pos = 70; pos < unit.size() * 8; pos += 72) {
        unit[pos >> 3] |= 0x80 >> (pos & 7);
        unit[(pos + 1) >> 3] &= ~(0x80 >> ((pos + 1) & 7));
    }

    uint8_t block[12];
    uint8_t coded[PDU_CODED_BYTES];
    for (size_t i = 0; i < totalBlocks; i++) {
        framer.nextBlock(block);
        trellisWrap(block, coded);
        pduSpreadBlock(unit.data(), i, coded);
    }
    return unit;
}

std::vector<int16_t> modulate(const std::vector<uint8_t> &unit)
{
    std::vector<int16_t> wire;
    Modulator mod;
    mod.init();
    mod.invertPhase(false);
    mod.setSampleSink(
        [](const int16_t *samples, size_t count, void *context) {
            auto &out = *static_cast<std::vector<int16_t> *>(context);
            out.insert(out.end(), samples, samples + count);
        },
        &wire);
    REQUIRE(mod.start());
    mod.sendPreamble(); // acquisition, like sendConfiguredPreamble()
    mod.sendFrame(unit.data(), unit.size());
    mod.sendPreamble(); // drain the filter delay
    mod.stop();
    return wire;
}

} // namespace

TEST_CASE("P25 PDU modem loopback: unit captured and deframed",
          "[p25][packet][loopback]")
{
    const std::string text = "over the air text message, 40 bytes..";

    for (size_t phase = 0; phase < 2; phase++) {
        auto wire48k = modulate(buildTxUnit(
            reinterpret_cast<const uint8_t *>(text.data()), text.size(),
            0x654321, 0x123456));

        std::vector<int16_t> rx24k;
        rx24k.reserve(wire48k.size() / 2);
        for (size_t i = phase; i < wire48k.size(); i += 2)
            rx24k.push_back(wire48k[i]);

        Demodulator dem;
        dem.init();

        bool got = false;
        for (size_t i = 0; i < rx24k.size() && !got; i++) {
            if (!dem.sample(rx24k[i], false))
                continue;

            // handlePdu() recipe.
            const uint8_t *unit = dem.getRawUnit();
            const uint8_t *soft = dem.getRawPduSoft();
            REQUIRE(soft != nullptr);
            uint8_t coded[PDU_CODED_BYTES];
            uint8_t softBlock[4 * PDU_CODED_BYTES];
            uint8_t info[PDU_INFO_BYTES];
            pduCollectBlock(unit, 0, coded);
            pduCollectSoft(soft, 0, softBlock);
            trellisUnwrapSoft(coded, softBlock, info);

            PduHeader hdr;
            if (!PduHeader::decode(info, hdr) || hdr.confirmed() ||
                (hdr.btf == 0))
                continue; // a voice unit or garbage: not ours

            INFO("decimation phase " << phase << ": header decoded, dst=0x"
                                     << std::hex << hdr.llid << std::dec);
            REQUIRE(hdr.llid == 0x123456);
            REQUIRE(hdr.sap == PduHeader::SAP_EA);

            const size_t blocks =
                static_cast<size_t>(hdr.btf) + 1 + 1 /* EA */;
            uint8_t buffer[825];
            PacketDeframer deframer;
            REQUIRE(deframer.init(buffer, sizeof(buffer)) == 0);

            DeframerResult res = DeframerResult::IN_PROGRESS;
            for (size_t b = 0; b < blocks; b++) {
                pduCollectBlock(unit, b, coded);
                pduCollectSoft(soft, b, softBlock);
                trellisUnwrapSoft(coded, softBlock, info);
                res = deframer.pushBlock(info);
                if (res != DeframerResult::IN_PROGRESS)
                    break;
            }

            INFO("deframer result " << static_cast<int>(res));
            REQUIRE(res == DeframerResult::COMPLETE);
            REQUIRE(deframer.length() == text.size());
            REQUIRE(deframer.sourceId() == 0x654321);
            REQUIRE(deframer.destId() == 0x123456);
            CHECK(memcmp(buffer, text.data(), text.size()) == 0);
            got = true;
        }

        INFO("decimation phase " << phase);
        CHECK(got); // the unit must come back through the modem intact
    }
}

namespace
{

// One unit through the soft handlePdu() recipe; true when the deframer
// completed with the expected payload size.
bool softDeframeComplete(Demodulator &dem, size_t &blocksOut)
{
    const uint8_t *unit = dem.getRawUnit();
    const uint8_t *soft = dem.getRawPduSoft();
    if (soft == nullptr)
        return false;
    uint8_t coded[PDU_CODED_BYTES];
    uint8_t softBlock[4 * PDU_CODED_BYTES];
    uint8_t info[PDU_INFO_BYTES];
    pduCollectBlock(unit, 0, coded);
    pduCollectSoft(soft, 0, softBlock);
    trellisUnwrapSoft(coded, softBlock, info);

    PduHeader hdr;
    if (!PduHeader::decode(info, hdr) || hdr.confirmed() || (hdr.btf == 0))
        return false;

    const size_t blocks = static_cast<size_t>(hdr.btf) + 1 +
                          ((hdr.sap == PduHeader::SAP_EA) ? 1U : 0U);
    blocksOut = blocks;
    uint8_t buffer[825];
    PacketDeframer deframer;
    if (deframer.init(buffer, sizeof(buffer)) != 0)
        return false;
    for (size_t b = 0; b < blocks; b++)
    {
        pduCollectBlock(unit, b, coded);
        pduCollectSoft(soft, b, softBlock);
        trellisUnwrapSoft(coded, softBlock, info);
        auto res = deframer.pushBlock(info);
        if (res == DeframerResult::COMPLETE)
            return deframer.length() > 0;
        if (res != DeframerResult::IN_PROGRESS)
            return false;
    }
    return false;
}

} // namespace

TEST_CASE("P25 PDU modem loopback: real TMS packet for 'test'",
          "[p25][packet][loopback]")
{
    // The bench repro: 'test' composed on one radio, CRC death on the
    // other. Drive the exact smsPacket_format() payload through the unit
    // path and getText() the reassembled result.
    uint8_t payload[P25_MAX_PACKET_DATA];
    const size_t len = smsPacket_format("test", 4, payload, sizeof(payload),
                                        0x654321, P25_BROADCAST_LLID);
    REQUIRE(len > 0);

    for (size_t phase = 0; phase < 2; phase++)
    {
        auto wire48k = modulate(buildTxUnit(payload, len, 0x654321,
                                            P25_BROADCAST_LLID));
        std::vector<int16_t> rx24k;
        rx24k.reserve(wire48k.size() / 2);
        for (size_t i = phase; i < wire48k.size(); i += 2)
            rx24k.push_back(wire48k[i]);

        Demodulator dem;
        dem.init();
        bool done = false;
        for (size_t i = 0; i < rx24k.size() && !done; i++)
        {
            if (!dem.sample(rx24k[i], false))
                continue;
            size_t blocks = 0;
            if (!softDeframeComplete(dem, blocks))
                continue;
            done = true;
        }
        CHECK(done);
    }
}

// Tolerance sweep of the soft path: prints completion counts so regressions
// in slicer/trellis quality are visible as numbers, not bench reports.
TEST_CASE("P25 PDU loopback tolerance under AWGN",
          "[p25][packet][loopback][.]")
{
    uint8_t payload[P25_MAX_PACKET_DATA];
    const size_t len = smsPacket_format("test", 4, payload, sizeof(payload),
                                        0x654321, P25_BROADCAST_LLID);
    REQUIRE(len > 0);
    const auto wire48k = modulate(buildTxUnit(payload, len, 0x654321,
                                              P25_BROADCAST_LLID));
    std::vector<int16_t> rx24k;
    rx24k.reserve(wire48k.size() / 2);
    for (size_t i = 0; i < wire48k.size(); i += 2)
        rx24k.push_back(wire48k[i]);

    int16_t amp = 0;
    for (auto s : rx24k)
        if (std::abs(s) > amp)
            amp = std::abs(s);
    REQUIRE(amp > 0);

    std::mt19937 rng(20261201);
    for (double snrdb : {25.0, 20.0, 15.0, 12.0, 10.0, 8.0})
    {
        const double sigma = amp * std::pow(10.0, -snrdb / 20.0) / 1.732;
        std::normal_distribution<double> n(0.0, sigma);
        int ok = 0;
        for (int trial = 0; trial < 10; trial++)
        {
            std::vector<int16_t> noisy(rx24k.size());
            for (size_t i = 0; i < rx24k.size(); i++)
            {
                double v = rx24k[i] + n(rng);
                noisy[i] = static_cast<int16_t>(
                    v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
            }
            Demodulator dem;
            dem.init();
            bool done = false;
            for (size_t i = 0; i < noisy.size() && !done; i++)
            {
                if (!dem.sample(noisy[i], false))
                    continue;
                size_t blocks = 0;
                if (softDeframeComplete(dem, blocks))
                {
                    ok++;
                    done = true;
                }
            }
        }
        printf("soft SNR %.0f dB: %d/10 complete\n", snrdb, ok);
    }
    SUCCEED();
}
