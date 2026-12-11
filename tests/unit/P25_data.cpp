/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstring>

#include "protocols/P25/P25Data.h"
#include "protocols/P25/P25Defines.h"
#include "protocols/P25/P25LowSpeedData.h"
#include "protocols/P25/P25Utils.h"

/*
 * The header word MMDVMHost sends in every HDU, its DUMMY_HEADER constant
 * (P25Data.cpp, GPL-2.0-or-later): MI 0, MFID $00, ALGID $80, KID $0000 and
 * TGID 10101, already coded, without the status symbols.
 */
static constexpr uint8_t MMDVM_HEADER[81] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0xDC, 0x60, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x02, 0x93, 0xE7, 0x73, 0x77, 0x57, 0xD6, 0xD3, 0xCF, 0x77,
    0xEE, 0x82, 0x93, 0xE2, 0x2F, 0xF3, 0xD5, 0xF5, 0xBE, 0xBC, 0x54, 0x0D,
    0x9C, 0x29, 0x3E, 0x46, 0xE3, 0x28, 0xB0, 0xB7, 0x73, 0x76, 0x1E, 0x26,
    0x0C, 0x75, 0x5B, 0xF7, 0x4D, 0x5F, 0x5A, 0x37, 0x18,
};

static constexpr unsigned int HDR_START = 114U;
static constexpr unsigned int HDR_STOP = 780U;
static constexpr unsigned int MMDVM_TGID = 10101U;
// Any ALGID other than the clear one marks an encrypted call
static constexpr uint8_t ALGID_ENCRYPTED = 0x84U;

static constexpr uint8_t TEST_MI[P25_MI_LENGTH_BYTES] = {
    0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0, 0x11,
};

/* Low speed data: two octets and their parities, in LDU bits 1546-1578. */
static constexpr unsigned int LSD_START = 1546U;
static constexpr unsigned int LSD_STOP = 1578U;

/**
 * Parity the encoder sends for a low speed data octet.
 *
 * @param octet: LSD1 value.
 * @return its parity octet, as found in an encoded LDU.
 */
static uint8_t lsdParity(const uint8_t octet)
{
    CP25LowSpeedData lsd;
    lsd.setLSD1(octet);
    lsd.setLSD2(0x00U);

    uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES] = {};
    lsd.encode(unit);

    uint8_t words[4];
    CP25Utils::decode(unit, words, LSD_START, LSD_STOP);
    return words[1];
}

static void flipBit(uint8_t *data, const unsigned int bit)
{
    data[bit / 8] ^= static_cast<uint8_t>(0x80 >> (bit % 8));
}

TEST_CASE("P25 HDU of a clear group call matches MMDVMHost's", "[p25][hdu]")
{
    CP25Data data;
    data.reset();
    data.setLCF(P25_LCF_GROUP);
    data.setDstId(MMDVM_TGID);

    uint8_t unit[P25_HDR_FRAME_LENGTH_BYTES] = {};
    data.encodeHeader(unit);

    uint8_t ref[P25_HDR_FRAME_LENGTH_BYTES] = {};
    CP25Utils::encode(MMDVM_HEADER, ref, HDR_START, HDR_STOP);
    CHECK(memcmp(unit, ref, sizeof(unit)) == 0);
}

TEST_CASE("P25 HDU encode/decode round trip", "[p25][hdu]")
{
    CP25Data tx;
    tx.reset();
    tx.setMI(TEST_MI);
    tx.setMFId(0x00);
    tx.setAlgId(ALGID_ENCRYPTED);
    tx.setKId(0xBEEF);
    tx.setLCF(P25_LCF_GROUP);
    tx.setDstId(0xFFFE);

    uint8_t unit[P25_HDR_FRAME_LENGTH_BYTES] = {};
    tx.encodeHeader(unit);

    SECTION("clean")
    {
    }
    SECTION("one bit error in each of eight Golay words, and eight more "
            "words wrecked")
    {
        for (unsigned int w = 0; w < 8; w++)
            flipBit(unit, HDR_START + 2 + (18 * w));
        // Every fourth bit over 130 bits of the unit, status symbols
        // left alone: a handful of Golay words take more errors than
        // they correct, and the RS code has as many hex bits to repair.
        for (unsigned int bit = 480; bit < 610; bit += 4) {
            if ((bit % 72) < 70)
                flipBit(unit, bit);
        }
    }

    CP25Data rx;
    rx.reset();
    REQUIRE(rx.decodeHeader(unit));

    uint8_t mi[P25_MI_LENGTH_BYTES];
    rx.getMI(mi);
    CHECK(memcmp(mi, TEST_MI, sizeof(mi)) == 0);
    CHECK(rx.getMFId() == 0x00);
    CHECK(rx.getAlgId() == ALGID_ENCRYPTED);
    CHECK(rx.getKId() == 0xBEEF);
    CHECK(rx.getLCF() == P25_LCF_GROUP);
    CHECK(rx.getDstId() == 0xFFFE);
    CHECK(rx.isEncrypted());
}

TEST_CASE("P25 HDU of a unit-to-unit call has the null TGID", "[p25][hdu]")
{
    CP25Data tx;
    tx.reset();
    tx.setLCF(P25_LCF_PRIVATE);
    tx.setDstId(1234567);

    uint8_t unit[P25_HDR_FRAME_LENGTH_BYTES] = {};
    tx.encodeHeader(unit);

    CP25Data rx;
    rx.reset();
    REQUIRE(rx.decodeHeader(unit));
    CHECK(rx.getLCF() == P25_LCF_PRIVATE);
    CHECK(rx.getDstId() == 0U);
    CHECK(rx.isEncrypted() == false);
}

TEST_CASE("P25 LDU2 encryption sync round trip", "[p25][ldu2]")
{
    CP25Data tx;
    tx.reset();

    SECTION("clear voice")
    {
        uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES] = {};
        tx.encodeLDU2(unit);

        CP25Data rx;
        rx.reset();
        rx.setAlgId(ALGID_ENCRYPTED);
        REQUIRE(rx.decodeLDU2(unit));
        CHECK(rx.getAlgId() == P25_ALGO_UNENCRYPT);
        CHECK(rx.getKId() == 0U);
        CHECK(rx.isEncrypted() == false);
    }

    SECTION("encrypted voice, with errors")
    {
        tx.setMI(TEST_MI);
        tx.setAlgId(ALGID_ENCRYPTED);
        tx.setKId(0x0102);

        uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES] = {};
        tx.encodeLDU2(unit);

        // One bit error in every group is within the Hamming code's
        // reach; a second one in the same word of the second group is
        // not, and leaves the RS code a wrong hex bit to correct.
        static constexpr unsigned int GROUPS[] = { 410, 600,  788,
                                                   978, 1168, 1356 };
        for (unsigned int g : GROUPS)
            flipBit(unit, g + 3);
        flipBit(unit, 600 + 5);

        CP25Data rx;
        rx.reset();
        REQUIRE(rx.decodeLDU2(unit));

        uint8_t mi[P25_MI_LENGTH_BYTES];
        rx.getMI(mi);
        CHECK(memcmp(mi, TEST_MI, sizeof(mi)) == 0);
        CHECK(rx.getAlgId() == ALGID_ENCRYPTED);
        CHECK(rx.getKId() == 0x0102);
        CHECK(rx.isEncrypted());
    }
}

TEST_CASE("P25 LDU1 link control survives a damaged hex bit", "[p25][ldu1]")
{
    CP25Data tx;
    tx.reset();
    tx.setLCF(P25_LCF_PRIVATE);
    tx.setSrcId(1234567);
    tx.setDstId(7654321);

    uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES] = {};
    tx.encodeLDU1(unit);

    // Two bit errors in one Hamming word: one wrong hex bit for the RS
    flipBit(unit, 410 + 1);
    flipBit(unit, 410 + 4);

    CP25Data rx;
    rx.reset();
    REQUIRE(rx.decodeLDU1(unit));
    CHECK(rx.getLCF() == P25_LCF_PRIVATE);
    CHECK(rx.getSrcId() == 1234567U);
    CHECK(rx.getDstId() == 7654321U);
}

TEST_CASE("P25 LDU1 link control is read only under a standard MFID",
          "[p25][ldu1]")
{
    // An LC with a manufacturer's MFID: its octets are not the standard
    // layout, even with the opcode of a group call.
    static constexpr uint8_t MFID_MANUFACTURER = 0x90;

    CP25Data tx;
    tx.reset();
    tx.setLCF(P25_LCF_GROUP);
    tx.setSrcId(1234567);
    tx.setDstId(1);

    uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES] = {};
    CP25Data rx;
    rx.reset();

    tx.setMFId(P25_MFID_STANDARD_ALT);
    tx.encodeLDU1(unit);
    REQUIRE(rx.decodeLDU1(unit));
    CHECK(rx.getDstId() == 1U);

    tx.setMFId(MFID_MANUFACTURER);
    tx.encodeLDU1(unit);
    CHECK_FALSE(rx.decodeLDU1(unit));
}

TEST_CASE("P25 LDU1 link control carries the emergency bit", "[p25][ldu1]")
{
    CP25Data tx;
    tx.reset();
    tx.setLCF(P25_LCF_GROUP);
    tx.setSrcId(1234567);
    tx.setDstId(1);

    uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES] = {};
    CP25Data rx;
    rx.reset();

    SECTION("A routine group call has it clear")
    {
        tx.encodeLDU1(unit);
        REQUIRE(rx.decodeLDU1(unit));
        CHECK_FALSE(rx.getEmergency());
    }

    SECTION("An emergency group call has it set")
    {
        tx.setEmergency(true);
        tx.encodeLDU1(unit);
        REQUIRE(rx.decodeLDU1(unit));
        CHECK(rx.getEmergency());
        CHECK(rx.getLCF() == P25_LCF_GROUP);
        CHECK(rx.getSrcId() == 1234567U);
        CHECK(rx.getDstId() == 1U);
    }

    SECTION("A unit-to-unit call never carries it")
    {
        // Its service options are reserved on a conventional channel
        // (TIA-102.BAAD-B 6.4.1.1)
        uint8_t routine[P25_LDU_FRAME_LENGTH_BYTES] = {};
        tx.setLCF(P25_LCF_PRIVATE);
        tx.encodeLDU1(routine);
        tx.setEmergency(true);
        tx.encodeLDU1(unit);
        CHECK(memcmp(unit, routine, sizeof(unit)) == 0);
    }
}

TEST_CASE("P25 voice plays only once known to be clear", "[p25][encryption]")
{
    CP25Data tx;
    tx.reset();
    uint8_t clearLdu2[P25_LDU_FRAME_LENGTH_BYTES] = {};
    tx.encodeLDU2(clearLdu2);

    tx.setAlgId(ALGID_ENCRYPTED);
    tx.setLCF(P25_LCF_GROUP);
    tx.setDstId(1);
    uint8_t encHdu[P25_HDR_FRAME_LENGTH_BYTES] = {};
    tx.encodeHeader(encHdu);
    uint8_t encLdu2[P25_LDU_FRAME_LENGTH_BYTES] = {};
    tx.encodeLDU2(encLdu2);

    CP25Data rx;
    rx.reset();

    SECTION("a call entered late is muted until its ALGID is known")
    {
        CHECK(rx.isClear() == false);
        CHECK(rx.isEncrypted() == false);

        REQUIRE(rx.decodeLDU2(clearLdu2));
        CHECK(rx.isClear());
        CHECK(rx.isEncrypted() == false);
    }

    SECTION("an encrypted header mutes the call")
    {
        REQUIRE(rx.decodeHeader(encHdu));
        CHECK(rx.isClear() == false);
        CHECK(rx.isEncrypted());
        CHECK(rx.getAlgId() == ALGID_ENCRYPTED);
    }

    SECTION("an encrypted LDU2 mutes a call that started clear")
    {
        REQUIRE(rx.decodeLDU2(clearLdu2));
        REQUIRE(rx.decodeLDU2(encLdu2));
        CHECK(rx.isClear() == false);
        CHECK(rx.isEncrypted());
    }

    SECTION("an undecodable encryption sync leaves the call muted")
    {
        uint8_t bad[P25_LDU_FRAME_LENGTH_BYTES];
        memcpy(bad, clearLdu2, sizeof(bad));
        for (unsigned int bit = 410; bit < 1398; bit += 3)
            bad[bit / 8] ^= static_cast<uint8_t>(0x80 >> (bit % 8));

        CHECK(rx.decodeLDU2(bad) == false);
        CHECK(rx.isClear() == false);
    }

    SECTION("a new call forgets the last one's encryption sync")
    {
        REQUIRE(rx.decodeHeader(encHdu));
        rx.reset();
        CHECK(rx.isClear() == false);
        CHECK(rx.isEncrypted() == false);
    }
}

TEST_CASE("P25 low speed data parity is linear over all 256 octets",
          "[p25][lsd]")
{
    // The parity code is linear: the parity of an octet is the XOR of the
    // parities of its set bits. A table entry out of place breaks this.
    for (unsigned int octet = 0; octet < 0x100U; octet++) {
        uint8_t expected = 0;
        for (unsigned int bit = 0; bit < 8; bit++) {
            if ((octet & (1U << bit)) != 0)
                expected ^= lsdParity(static_cast<uint8_t>(1U << bit));
        }

        INFO("octet " << octet);
        REQUIRE(lsdParity(static_cast<uint8_t>(octet)) == expected);
    }
}

TEST_CASE("P25 low speed data round trip with an error", "[p25][lsd]")
{
    for (unsigned int octet = 0; octet < 0x100U; octet++) {
        CP25LowSpeedData tx;
        tx.setLSD1(static_cast<uint8_t>(octet));
        tx.setLSD2(static_cast<uint8_t>(~octet));

        uint8_t unit[P25_LDU_FRAME_LENGTH_BYTES] = {};
        tx.encode(unit);
        flipBit(unit, LSD_START + 3U);

        CP25LowSpeedData rx;
        rx.process(unit);
        INFO("octet " << octet);
        REQUIRE(rx.getLSD1() == octet);
        REQUIRE(rx.getLSD2() == static_cast<uint8_t>(~octet));
    }
}

TEST_CASE("P25 unit-to-unit call: LCF $03 link control and null TGID header",
          "[p25][ldu1][hdu]")
{
    // The largest unit IDs on the air, both ways (TIA-102.BAAD-B 6.1.1.1)
    static constexpr unsigned int SRC = 9999999U;
    static constexpr unsigned int DST = 1U;

    // A group call set up before: the new call replaces all of it
    CP25Data tx;
    tx.setVoiceCall(DST, 1234, false);
    tx.setEmergency(true);
    tx.setVoiceCall(SRC, DST, true);

    uint8_t ldu1[P25_LDU_FRAME_LENGTH_BYTES] = {};
    tx.encodeLDU1(ldu1);
    uint8_t hdu[P25_HDR_FRAME_LENGTH_BYTES] = {};
    tx.encodeHeader(hdu);

    CP25Data rx;
    rx.reset();
    REQUIRE(rx.decodeLDU1(ldu1));
    CHECK(rx.getLCF() == P25_LCF_PRIVATE);
    CHECK(rx.getMFId() == P25_MFID_STANDARD);
    CHECK(rx.getSrcId() == SRC);
    CHECK(rx.getDstId() == DST);
    CHECK(rx.getEmergency() == false);

    CP25Data hdr;
    hdr.reset();
    REQUIRE(hdr.decodeHeader(hdu));
    CHECK(hdr.getLCF() == P25_LCF_PRIVATE);
    CHECK(hdr.getDstId() == 0U);
    CHECK(hdr.isClear());
}

TEST_CASE("P25 group call: LCF $00 link control and the TGID in the header",
          "[p25][ldu1][hdu]")
{
    CP25Data tx;
    tx.setVoiceCall(1234567U, 9999999U, true);
    tx.setVoiceCall(1234567U, 0xFFFEU, false);

    uint8_t ldu1[P25_LDU_FRAME_LENGTH_BYTES] = {};
    tx.encodeLDU1(ldu1);
    uint8_t hdu[P25_HDR_FRAME_LENGTH_BYTES] = {};
    tx.encodeHeader(hdu);

    CP25Data rx;
    rx.reset();
    REQUIRE(rx.decodeLDU1(ldu1));
    CHECK(rx.getLCF() == P25_LCF_GROUP);
    CHECK(rx.getSrcId() == 1234567U);
    CHECK(rx.getDstId() == 0xFFFEU);

    // The header TGID equals the link control's (TIA-102.BAAD-B 6.1.1.1)
    CP25Data hdr;
    hdr.reset();
    REQUIRE(hdr.decodeHeader(hdu));
    CHECK(hdr.getLCF() == P25_LCF_GROUP);
    CHECK(hdr.getDstId() == rx.getDstId());
    CHECK(hdr.isClear());
}
