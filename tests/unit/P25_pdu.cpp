/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>
#include <cstring>
#include <string>
#include <vector>
#include "protocols/P25/PduHeader.hpp"
#include "protocols/P25/DataTrellis.hpp"
#include "core/crc.h"
#include "protocols/P25/PacketFramer.hpp"
#include "protocols/P25/PacketDeframer.hpp"

using namespace P25;

/*
 * Golden vectors emitted by tests/golden/p25_pdu_golden.py, whose trellis,
 * interleave and CRC functions are quoted from op25's p25craft.py.  The
 * C++ half must agree with the reference generator, not only with itself.
 */

// unconfirmed U-PDU, EA SAP, I/O=1, LLID=0x123456, BTF=2, POC=3, DHO=14
static const uint8_t golden_pdu_header_ea[] = {
    0x35, 0xdf, 0x00, 0x12, 0x34, 0x56, 0x82, 0x03, 0x00, 0x0e, 0x95, 0x19,
};

// unconfirmed, SAP=4 packet data, LLID broadcast, BTF=0, DHO=2
static const uint8_t golden_pdu_header_bcast[] = {
    0x35, 0xc4, 0x00, 0xff, 0xff, 0xff, 0x80, 0x00, 0x00, 0x02, 0xba, 0x8b,
};

// confirmed, BTF=127, POC=11, N(S)=5, FSNF=8, DHO=14
static const uint8_t golden_pdu_header_conf[] = {
    0x76, 0xdf, 0x00, 0x00, 0x00, 0x01, 0xff, 0x0b, 0x58, 0x0e, 0x0f, 0xdb,
};

// EA second header: source LLID=0x654321, inner SAP=4
static const uint8_t golden_pdu_second_header[] = {
    0x15, 0xc4, 0x00, 0x65, 0x43, 0x21, 0x00, 0x00, 0x00, 0x00, 0x19, 0x35,
};

// trellis_1_2 + data_interleave of info octets 0x00..0x0b, MSB first
static const uint8_t golden_trellis_interleaved[] = {
    0x00, 0x02, 0x00, 0x02, 0x03, 0x02, 0x02, 0x01, 0x01, 0x01, 0x00,
    0x02, 0x03, 0x02, 0x02, 0x01, 0x01, 0x01, 0x00, 0x02, 0x03, 0x02,
    0x02, 0x01, 0x01, 0x01, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x00,
    0x02, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02,
    0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x00, 0x02, 0x00,
    0x02, 0x00, 0x02, 0x03, 0x00, 0x03, 0x00, 0x03, 0x00, 0x03, 0x00,
    0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x01, 0x00, 0x02, 0x03,
    0x00, 0x00, 0x01, 0x03, 0x03, 0x03, 0x02, 0x00, 0x00, 0x03, 0x01,
    0x00, 0x03, 0x02, 0x01, 0x01, 0x03, 0x02, 0x02, 0x01, 0x00,
};

TEST_CASE("P25 PduHeader: golden encode and decode", "[p25][packet]")
{
    // Encode must be bit-exact against the reference generator.
    uint8_t block[12];

    PduHeader hdr;
    hdr.sap = 0x1f;
    hdr.llid = 0x123456;
    hdr.btf = 2;
    hdr.poc = 3;
    hdr.dho = 14;
    hdr.encode(block);
    CHECK(memcmp(block, golden_pdu_header_ea, 12) == 0);

    // Decode must recover every field from the reference words.
    PduHeader d;
    REQUIRE(PduHeader::decode(golden_pdu_header_ea, d));
    CHECK(d.fmt == PduHeader::FMT_UNCONFIRMED);
    CHECK_FALSE(d.confirmed());
    CHECK(d.outbound);
    CHECK(d.sap == 0x1f);
    CHECK(d.llid == 0x123456);
    CHECK(d.fmf);
    CHECK(d.btf == 2);
    CHECK(d.poc == 3);
    CHECK(d.dho == 14);

    REQUIRE(PduHeader::decode(golden_pdu_header_bcast, d));
    CHECK(d.sap == 0x04);
    CHECK(d.llid == 0xFFFFFF);
    CHECK(d.btf == 0);

    REQUIRE(PduHeader::decode(golden_pdu_header_conf, d));
    CHECK(d.confirmed());
    CHECK(d.btf == 127);
    CHECK(d.poc == 11);
    CHECK(d.ns == 5);
    CHECK(d.fsnf == 8);

    // Second header: source address, I/O cleared, octets 6-9 unused.
    REQUIRE(PduHeader::decode(golden_pdu_second_header, d));
    CHECK_FALSE(d.outbound);
    CHECK(d.sap == 0x04);
    CHECK(d.llid == 0x654321);
    CHECK_FALSE(d.fmf);

    // One flipped bit anywhere breaks the CRC check.
    memcpy(block, golden_pdu_header_ea, 12);
    block[7] ^= 0x01;
    CHECK_FALSE(PduHeader::decode(block, d));

    // CRC golden from the generator.
    CHECK(PduHeader::crcCcitt(golden_pdu_header_ea) == 0x9519);
}

TEST_CASE("P25 trellis: golden vector and Viterbi correction", "[p25][packet]")
{
    uint8_t info[12], coded[PDU_CODED_BYTES], decoded[12];
    for (unsigned i = 0; i < 12; i++)
        info[i] = static_cast<uint8_t>(i);

    Trellis::encode(info, coded);
    uint8_t unpacked[98];
    for (unsigned k = 0; k < 98; k++)
        unpacked[k] = (coded[k / 4] >> (6 - 2 * (k % 4))) & 0x03U;
    CHECK(memcmp(unpacked, golden_trellis_interleaved, 98) == 0);

    uint8_t goldenCoded[PDU_CODED_BYTES] = {};
    for (unsigned k = 0; k < 98; k++)
        goldenCoded[k / 4] |= static_cast<uint8_t>(golden_trellis_interleaved[k]
                                                   << (6 - 2 * (k % 4)));
    Trellis::decode(goldenCoded, decoded);
    CHECK(memcmp(decoded, info, 12) == 0);

    // The rate 1/2 code corrects scattered bit errors: sweep one flipped
    // bit through the whole block, the decode must never break.
    for (unsigned bit = 0; bit < Trellis::BLOCK_BITS; bit += 7) {
        uint8_t broken[PDU_CODED_BYTES];
        memcpy(broken, goldenCoded, sizeof(broken));
        broken[bit >> 3] ^= 0x80 >> (bit & 7);
        Trellis::decode(broken, decoded);
        CHECK(memcmp(decoded, info, 12) == 0);
    }

    // Two simultaneous dibit errors far apart still recover.
    uint8_t broken[PDU_CODED_BYTES];
    memcpy(broken, goldenCoded, sizeof(broken));
    broken[1] ^= 0x30;
    broken[20] ^= 0x0C;
    Trellis::decode(broken, decoded);
    CHECK(memcmp(decoded, info, 12) == 0);
}

TEST_CASE("P25 CRC-32 packet golden", "[p25][packet]")
{
    const char *payload = "openrtx p25 text golden payload";
    uint32_t crc = crc32Final(
        crc_32Msb(crc32Init(), reinterpret_cast<const uint8_t *>(payload),
                  strlen(payload)));
    CHECK(crc == 0xCFB7673Bu);
}

TEST_CASE("P25 PDU unit length arithmetic", "[p25][packet]")
{
    // unit = 9 * ceil((56 + 98*blocks) / 35) bytes, status dibits and the
    // trailing null fill included (BAAA-B 7.2.4).
    CHECK(pduUnitBytes(1) == 45);
    CHECK(pduUnitBytes(2) == 72);
    CHECK(pduUnitBytes(3) == 90);
    CHECK(pduUnitBytes(129) == 3267);
    CHECK(pduBlockStartSlot(0) == 57);
}

namespace
{

// Build the raw unit bytes the way the opmode does: blocks trellised into
// their slots. Status dibits are left zero (collect skips those slots).
std::vector<uint8_t> buildUnit(PacketFramer &framer)
{
    const size_t unitLen = pduUnitBytes(framer.totalBlocks());
    std::vector<uint8_t> unit(unitLen, 0);

    uint8_t block[12];
    uint8_t coded[PDU_CODED_BYTES];
    for (size_t i = 0; i < framer.totalBlocks(); i++) {
        framer.nextBlock(block);
        Trellis::encode(block, coded);
        pduSpreadBlock(unit.data(), i, coded);
    }
    return unit;
}

// Feed one raw unit into a deframer the way the opmode does.
DeframerResult runUnit(PacketDeframer &deframer, const uint8_t *unit,
                       size_t totalBlocks)
{
    uint8_t coded[PDU_CODED_BYTES];
    uint8_t info[PDU_INFO_BYTES];
    DeframerResult res = DeframerResult::IN_PROGRESS;
    for (size_t i = 0; i < totalBlocks; i++) {
        pduCollectBlock(unit, i, coded);
        Trellis::decode(coded, info);
        res = deframer.pushBlock(info);
        if (res != DeframerResult::IN_PROGRESS)
            break;
    }
    return res;
}

} // namespace

TEST_CASE("P25 framer/deframer round trip over the raw unit", "[p25][packet]")
{
    struct Case {
        size_t len;
        uint8_t btf;
        uint8_t poc;
    };
    const Case cases[] = {
        { 1, 2, 7 },  { 8, 2, 0 },    { 9, 3, 11 },    { 12, 3, 8 },
        { 13, 3, 7 }, { 120, 12, 2 }, { 825, 71, 10 },
    };

    for (const auto &c : cases) {
        CAPTURE(c.len);
        std::string text(c.len, '\0');
        for (size_t i = 0; i < c.len; i++)
            text[i] = static_cast<char>('A' + (i % 26));

        PacketFramer framer;
        REQUIRE(framer.init(reinterpret_cast<const uint8_t *>(text.data()),
                            c.len, 0x654321, 0x123456));
        CHECK(framer.totalBlocks() == 1 + c.btf);

        std::vector<uint8_t> unit = buildUnit(framer);
        REQUIRE(unit.size() == pduUnitBytes(1 + c.btf));

        uint8_t buffer[825];
        PacketDeframer deframer;
        REQUIRE(deframer.init(buffer, sizeof(buffer)) == 0);
        REQUIRE(runUnit(deframer, unit.data(), 1 + c.btf)
                == DeframerResult::COMPLETE);
        CHECK(deframer.length() == c.len);
        CHECK(deframer.sourceId() == 0x654321);
        CHECK(deframer.destId() == 0x123456);
        CHECK(memcmp(buffer, text.data(), c.len) == 0);
    }
}

TEST_CASE("P25 deframer: error paths", "[p25][packet]")
{
    std::string text(100, 'x');
    PacketFramer framer;
    REQUIRE(framer.init(reinterpret_cast<const uint8_t *>(text.data()),
                        text.size(), 123456, 654321));
    std::vector<uint8_t> unit = buildUnit(framer);

    // Capacity below the payload: overflow at the header block.
    {
        uint8_t buffer[50];
        PacketDeframer deframer;
        REQUIRE(deframer.init(buffer, sizeof(buffer)) == 0);
        CHECK(runUnit(deframer, unit.data(), framer.totalBlocks())
              == DeframerResult::ERR_OVERFLOW);
    }

    // Corrupted payload octet that survives the trellis: the packet CRC
    // catches it.  Corrupt the coded block right at the start of the data
    // and re-encode a whole wrong block by hand instead: push a header-
    // valid stream whose last block carries a bad CRC field.
    {
        uint8_t coded[PDU_CODED_BYTES];
        uint8_t info[PDU_INFO_BYTES];
        uint8_t buffer[825];
        PacketDeframer deframer;
        REQUIRE(deframer.init(buffer, sizeof(buffer)) == 0);

        pduCollectBlock(unit.data(), 0, coded);
        Trellis::decode(coded, info);
        REQUIRE(deframer.pushBlock(info) == DeframerResult::IN_PROGRESS);
        pduCollectBlock(unit.data(), 1, coded);
        Trellis::decode(coded, info);
        REQUIRE(deframer.pushBlock(info) == DeframerResult::IN_PROGRESS);
        for (size_t i = 2; i + 1 < framer.totalBlocks(); i++) {
            pduCollectBlock(unit.data(), i, coded);
            Trellis::decode(coded, info);
            REQUIRE(deframer.pushBlock(info) == DeframerResult::IN_PROGRESS);
        }
        // Last block, payload byte flipped: CRC must fail.
        pduCollectBlock(unit.data(), framer.totalBlocks() - 1, coded);
        Trellis::decode(coded, info);
        info[0] ^= 0x01;
        CHECK(deframer.pushBlock(info) == DeframerResult::ERR_CRC);
    }

    // A second header with a broken CRC is structural garbage.
    {
        uint8_t coded[PDU_CODED_BYTES];
        uint8_t info[PDU_INFO_BYTES];
        uint8_t buffer[825];
        PacketDeframer deframer;
        REQUIRE(deframer.init(buffer, sizeof(buffer)) == 0);

        pduCollectBlock(unit.data(), 0, coded);
        Trellis::decode(coded, info);
        REQUIRE(deframer.pushBlock(info) == DeframerResult::IN_PROGRESS);
        pduCollectBlock(unit.data(), 1, coded);
        Trellis::decode(coded, info);
        info[1] ^= 0x01; // second header content tampered
        CHECK(deframer.pushBlock(info) == DeframerResult::ERR_INVALID_FRAME);
    }

    // Confirmed delivery is not framed: rejected at the header.
    {
        uint8_t buffer[825];
        PacketDeframer deframer;
        REQUIRE(deframer.init(buffer, sizeof(buffer)) == 0);
        CHECK(deframer.pushBlock(golden_pdu_header_conf)
              == DeframerResult::ERR_INVALID_FRAME);
    }
}

TEST_CASE("P25 deframer: packet without a second header", "[p25][packet]")
{
    // Header with SAP=4 (no EA): data starts right after it.
    const std::string text = "no extended addressing here";
    const size_t region = ((text.size() + 4 + 11) / 12) * 12;
    const uint8_t btf = static_cast<uint8_t>(region / 12);
    const uint8_t poc = static_cast<uint8_t>(region - text.size() - 4);

    std::vector<uint8_t> data(region, 0);
    memcpy(data.data(), text.data(), text.size());
    uint32_t crc = crc32Final(crc_32Msb(crc32Init(), data.data(), region - 4));
    data[region - 4] = static_cast<uint8_t>(crc >> 24);
    data[region - 3] = static_cast<uint8_t>(crc >> 16);
    data[region - 2] = static_cast<uint8_t>(crc >> 8);
    data[region - 1] = static_cast<uint8_t>(crc);

    uint8_t buffer[825];
    PacketDeframer deframer;
    REQUIRE(deframer.init(buffer, sizeof(buffer)) == 0);

    PduHeader hdr;
    hdr.sap = 0x04;
    hdr.llid = 0x00FFFFFF;
    hdr.btf = btf;
    hdr.poc = poc;
    hdr.dho = 2;
    uint8_t block[12];
    hdr.encode(block);
    REQUIRE(deframer.pushBlock(block) == DeframerResult::IN_PROGRESS);

    DeframerResult res = DeframerResult::IN_PROGRESS;
    for (size_t b = 0; b < btf; b++) {
        REQUIRE(deframer.pushBlock(&data[b * 12])
                == (b + 1 == btf ? DeframerResult::COMPLETE :
                                   DeframerResult::IN_PROGRESS));
    }
    CHECK(deframer.length() == text.size());
    CHECK(deframer.sourceId() == 0);
    CHECK(deframer.destId() == 0x00FFFFFF);
    CHECK(memcmp(buffer, text.data(), text.size()) == 0);
    (void)res;
}

TEST_CASE("P25 deframer: encrypted user data is refused", "[p25][packet]")
{
    uint8_t buffer[825];
    uint8_t block[12];
    PacketDeframer deframer;
    REQUIRE(deframer.init(buffer, sizeof(buffer)) == 0);

    // Encrypted SAP in the header of a packet without enhanced addressing
    PduHeader hdr;
    hdr.sap = PduHeader::SAP_ENCRYPTED;
    hdr.llid = 0x123456;
    hdr.btf = 2;
    hdr.encode(block);
    CHECK(deframer.pushBlock(block) == DeframerResult::ERR_ENCRYPTED);

    // Encrypted SAP in the second header of an enhanced addressing packet
    deframer.reset();
    hdr.sap = PduHeader::SAP_EA;
    hdr.encode(block);
    REQUIRE(deframer.pushBlock(block) == DeframerResult::IN_PROGRESS);

    PduHeader second;
    second.sap = PduHeader::SAP_ENCRYPTED;
    second.llid = 0x654321;
    second.outbound = false;
    second.fmf = false;
    second.encode(block);
    CHECK(deframer.pushBlock(block) == DeframerResult::ERR_ENCRYPTED);
}
