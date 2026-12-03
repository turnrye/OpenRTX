/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The P25 encoder and decoder against the transmitter test vectors of
 * TIA-102.BAAB-B Annex B (P25_baab_vectors.h).
 *
 * A data unit is built the way OpMode_P25 builds one: frame sync and NID,
 * the header or link control and encryption sync of CP25Data, nine IMBE
 * frames through CP25Audio, the low speed data of CP25LowSpeedData. The
 * IMBE frames are the fixed ones of the vector, as BAAB-B 4.6 has the
 * transmitter under test send them. The status symbols are the vector's:
 * a subscriber sends 00 or 10 as it sees the channel (BAAB-B 5.3), and
 * OpMode_P25 always sends 10, so they are not what the encoder is tested
 * on here. The result must equal the vector bit for bit.
 *
 * Decoding runs the other way: each vector, as received, must give back
 * the fields it was made from.
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#include "protocols/P25/P25Audio.h"
#include "protocols/P25/P25Data.h"
#include "protocols/P25/P25Defines.h"
#include "protocols/P25/P25LowSpeedData.h"
#include "protocols/P25/P25Utils.h"
#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "P25_baab_vectors.h"

using namespace P25;

/// Bits of a microslot, the span of one status symbol.
static constexpr size_t MICROSLOT_BITS = 72;

/// Low speed data of an LDU: its bits, status symbols included.
static constexpr size_t LSD_START = 1546;
static constexpr size_t LSD_STOP = 1578;

/// Voice frames of an LDU.
static constexpr size_t IMBE_FRAMES = 9;

/// Bytes of a packed IMBE frame, u_0 to u_7.
static constexpr size_t IMBE_BYTES = 11;

/// Width of each IMBE vector u_0 to u_7, in bits (TIA-102.BABA-A 7.1).
static constexpr std::array<uint8_t, 8> IMBE_WIDTHS = { 12, 12, 12, 12,
                                                        11, 11, 11, 7 };

using Unit = std::array<uint8_t, FRAME_BYTES>;

static uint8_t nibble(const char c)
{
    return (c <= '9') ? (c - '0') : (c - 'a' + 10);
}

static size_t unitBytes(const BaabVector &v)
{
    return strlen(v.hex) / 2;
}

static Unit expected(const BaabVector &v)
{
    Unit unit = {};
    for (size_t i = 0; i < unitBytes(v); i++)
        unit[i] = (nibble(v.hex[2 * i]) << 4) | nibble(v.hex[2 * i + 1]);

    return unit;
}

static bool bitAt(const uint8_t *data, const size_t pos)
{
    return (data[pos / 8] >> (7 - (pos % 8))) & 1;
}

static void setBit(uint8_t *data, const size_t pos, const bool bit)
{
    const uint8_t mask = 0x80 >> (pos % 8);
    if (bit)
        data[pos / 8] |= mask;
    else
        data[pos / 8] &= ~mask;
}

/**
 * Pack one frame's u_0 to u_7 into the 88 bits CP25Audio takes.
 */
static void packImbe(const uint16_t *u, uint8_t *out)
{
    memset(out, 0, IMBE_BYTES);
    size_t pos = 0;
    for (size_t i = 0; i < IMBE_WIDTHS.size(); i++) {
        for (int b = IMBE_WIDTHS[i] - 1; b >= 0; b--)
            setBit(out, pos++, (u[i] >> b) & 1);
    }
}

/**
 * Position in the data unit of bit k of a field starting at `start`,
 * stepping over the status symbols as CP25Utils does.
 */
static size_t fieldBit(const size_t start, const size_t k)
{
    size_t pos = start;
    for (size_t n = 0;; pos++) {
        if ((pos % MICROSLOT_BITS) >= P25_SS0_START)
            continue;
        if (n == k)
            return pos;
        n++;
    }
}

static void setStatusSymbols(uint8_t *unit, const BaabVector &v)
{
    const size_t slots = strlen(v.ssym);
    for (size_t k = 0; k < slots; k++) {
        const uint8_t ss = v.ssym[k] - '0';
        const size_t pos = (k * MICROSLOT_BITS) + P25_SS0_START;
        setBit(unit, pos, ss & 2);
        setBit(unit, pos + 1, ss & 1);
    }
}

/**
 * Build a vector's data unit from its fields, as OpMode_P25 does.
 */
static Unit encode(const BaabVector &v)
{
    Unit unit = {};
    for (size_t i = 0; i < FS_SYNC_BYTES.size(); i++)
        unit[i] = FS_SYNC_BYTES[i];

    uint8_t nid[Nid::BYTES];
    Nid::encode(v.nac, v.duid, nid);
    Nid::toFrame(nid, unit.data());

    CP25Data data;
    data.reset();
    data.setMFId(v.mfid);
    data.setLCF(v.lcf);
    data.setEmergency(v.emergency);
    data.setSrcId(v.src);
    data.setDstId((v.lcf == P25_LCF_PRIVATE) ? v.dst : v.tgid);
    data.setMI(v.mi);
    data.setAlgId(v.algid);
    data.setKId(v.kid);

    switch (v.duid) {
        case Nid::DUID_HDU:
            data.encodeHeader(unit.data());
            break;
        case Nid::DUID_LDU1:
            data.encodeLDU1(unit.data());
            break;
        case Nid::DUID_LDU2:
            data.encodeLDU2(unit.data());
            break;
        default:
            break;
    }

    if ((v.duid == Nid::DUID_LDU1) || (v.duid == Nid::DUID_LDU2)) {
        CP25Audio audio;
        for (size_t n = 0; n < IMBE_FRAMES; n++) {
            uint8_t imbe[IMBE_BYTES];
            packImbe(v.imbe[n], imbe);
            audio.encode(unit.data(), imbe, n);
        }

        CP25LowSpeedData lsd;
        lsd.setLSD1(v.lsd[0]);
        lsd.setLSD2(v.lsd[1]);
        lsd.encode(unit.data());
    }

    setStatusSymbols(unit.data(), v);
    return unit;
}

/**
 * Bits that differ between two data units, and the first of them.
 */
static size_t bitErrors(const Unit &a, const Unit &b, const size_t bytes,
                        size_t &first)
{
    size_t errors = 0;
    first = 0;
    for (size_t i = 0; i < bytes * 8; i++) {
        if (bitAt(a.data(), i) != bitAt(b.data(), i)) {
            if (errors == 0)
                first = i;
            errors++;
        }
    }

    return errors;
}

static void checkEncoder(const BaabVector &v)
{
    const Unit want = expected(v);
    const Unit got = encode(v);
    REQUIRE(unitBytes(v) == Nid::frameBytes(v.duid));

    size_t first;
    const size_t errors = bitErrors(want, got, unitBytes(v), first);
    INFO(v.name << ": " << errors << " bits differ, the first at bit "
                << first);
    CHECK(errors == 0);
}

static std::vector<const BaabVector *> select(const uint8_t section,
                                              const uint8_t duid)
{
    std::vector<const BaabVector *> out;
    for (const auto &v : BAAB_VECTORS)
        if ((v.section == section) && (v.duid == duid))
            out.push_back(&v);

    return out;
}

/*
 * The low speed data octets the encoder gets wrong: CCS_PARITY in
 * P25LowSpeedData.cpp lacks the entry of $5B, so every octet from $5B on
 * takes the parity of the next one (and $FF reads past the table).
 */
static constexpr uint8_t LSD_FIRST_WRONG = 0x5B;

static bool lsdEncodable(const BaabVector &v)
{
    return (v.lsd[0] < LSD_FIRST_WRONG) && (v.lsd[1] < LSD_FIRST_WRONG);
}

TEST_CASE("BAAB-B B.1 network access code: TDU encoder", "[p25][baab]")
{
    const auto vectors = select(1, Nid::DUID_TDU);
    REQUIRE(vectors.size() == 12);
    for (const auto *v : vectors)
        checkEncoder(*v);
}

TEST_CASE("BAAB-B B.2 status symbols: LDU1, LDU2 and TDU encoder",
          "[p25][baab]")
{
    for (const uint8_t duid : { Nid::DUID_LDU1, Nid::DUID_LDU2, Nid::DUID_TDU })
        for (const auto *v : select(2, duid))
            checkEncoder(*v);
}

TEST_CASE("BAAB-B B.2 and B.3 voice header: HDU encoder",
          "[p25][baab][!shouldfail]")
{
    // CP25Data::encodeHeader sends a fixed header, which carries neither
    // the talkgroup nor the message indicator and matches none of the
    // vectors: fails until the header is built from the call's fields
    const auto vectors = select(3, Nid::DUID_HDU);
    REQUIRE(vectors.size() == 16);
    for (const auto *v : vectors)
        checkEncoder(*v);
    for (const auto *v : select(2, Nid::DUID_HDU))
        checkEncoder(*v);
}

TEST_CASE("BAAB-B B.4 LDU1: group, unit-to-unit and emergency link control",
          "[p25][baab]")
{
    const auto vectors = select(4, Nid::DUID_LDU1);
    REQUIRE(vectors.size() == 49);
    for (const auto *v : vectors)
        checkEncoder(*v);
}

TEST_CASE("BAAB-B B.5 LDU2: encryption sync and low speed data", "[p25][baab]")
{
    const auto vectors = select(5, Nid::DUID_LDU2);
    REQUIRE(vectors.size() == 4);
    for (const auto *v : vectors)
        if (lsdEncodable(*v))
            checkEncoder(*v);
}

TEST_CASE("BAAB-B B.5 LDU2: low speed data $70 $80", "[p25][baab][!shouldfail]")
{
    // Fails until the low speed data parity table is complete
    for (const auto *v : select(5, Nid::DUID_LDU2))
        if (lsdEncodable(*v) == false)
            checkEncoder(*v);
}

TEST_CASE("Low speed data parity of every octet", "[p25][baab][!shouldfail]")
{
    // The (16,8,5) shortened cyclic code of TIA-102.BAAA-B 4.6 (table 2,
    // printed page 18): the codeword of each information bit, MSB first
    static constexpr std::array<uint16_t, 8> GENERATOR = {
        0x804E, 0x4027, 0x208F, 0x10DB, 0x08F1, 0x04E4, 0x0272, 0x0139,
    };

    // $FF is left out: its parity is read past the end of the table
    size_t wrong = 0;
    for (size_t octet = 0; octet < 0xFF; octet++) {
        uint16_t codeword = 0;
        for (size_t i = 0; i < GENERATOR.size(); i++)
            if (octet & (0x80 >> i))
                codeword ^= GENERATOR[i];

        Unit unit = {};
        CP25LowSpeedData lsd;
        lsd.setLSD1(octet);
        lsd.encode(unit.data());

        uint8_t got[4];
        CP25Utils::decode(unit.data(), got, LSD_START, LSD_STOP);
        if (got[1] != (codeword & 0xFF))
            wrong++;
    }

    INFO(wrong << " octets with the wrong parity");
    CHECK(wrong == 0);
}

TEST_CASE("BAAB-B B.6 silent audio: LDU1 and LDU2 encoder", "[p25][baab]")
{
    checkEncoder(*select(6, Nid::DUID_LDU1).at(0));
    checkEncoder(*select(6, Nid::DUID_LDU2).at(0));
}

TEST_CASE("BAAB-B B.10 voice receiver stimulus: LDU and TDU encoder",
          "[p25][baab]")
{
    for (const uint8_t duid : { Nid::DUID_LDU1, Nid::DUID_LDU2, Nid::DUID_TDU })
        for (const auto *v : select(10, duid))
            checkEncoder(*v);
}

TEST_CASE("BAAB-B vectors decode: NID", "[p25][baab]")
{
    for (const auto &v : BAAB_VECTORS) {
        const Unit unit = expected(v);
        uint8_t nid[Nid::BYTES];
        Nid::fromFrame(unit.data(), nid);

        uint16_t nac = 0;
        uint8_t duid = 0;
        INFO(v.name);
        REQUIRE(Nid::decode(nid, nac, duid));
        CHECK(nac == v.nac);
        CHECK(duid == v.duid);
    }
}

TEST_CASE("BAAB-B vectors decode: IMBE frames and low speed data",
          "[p25][baab]")
{
    for (const auto &v : BAAB_VECTORS) {
        if (v.imbe == nullptr)
            continue;

        Unit unit = expected(v);
        CP25Audio audio;
        INFO(v.name);
        CHECK(audio.process(unit.data()) == 0);

        for (size_t n = 0; n < IMBE_FRAMES; n++) {
            uint8_t want[IMBE_BYTES];
            uint8_t got[IMBE_BYTES];
            packImbe(v.imbe[n], want);
            audio.decode(unit.data(), got, n);
            INFO("frame " << n);
            CHECK(memcmp(want, got, IMBE_BYTES) == 0);
        }

        CP25LowSpeedData lsd;
        lsd.process(unit.data());
        CHECK(lsd.getLSD1() == v.lsd[0]);
        CHECK(lsd.getLSD2() == v.lsd[1]);
    }
}

TEST_CASE("BAAB-B vectors decode: LDU1 link control", "[p25][baab]")
{
    for (const auto &v : BAAB_VECTORS) {
        if (v.duid != Nid::DUID_LDU1)
            continue;

        const Unit unit = expected(v);
        CP25Data data;
        INFO(v.name);
        REQUIRE(data.decodeLDU1(unit.data()));
        CHECK(data.getLCF() == v.lcf);
        CHECK(data.getMFId() == v.mfid);
        CHECK(data.getSrcId() == v.src);
        CHECK(data.getEmergency() == v.emergency);
        if (v.lcf == P25_LCF_PRIVATE)
            CHECK(data.getDstId() == v.dst);
        else
            CHECK(data.getDstId() == v.tgid);
    }
}

TEST_CASE("BAAB-B vectors decode: LDU1 link control with a bit error in "
          "every Hamming codeword",
          "[p25][baab]")
{
    // The six LC fields of an LDU1, 40 bits each, of four Hamming (10,6,3)
    // codewords (TIA-102.BAAA-B 5.6, figure 5-7): one error in each
    static constexpr std::array<size_t, 6> LC_FIELDS = { 410, 600,  788,
                                                         978, 1168, 1356 };
    for (const auto *v : select(4, Nid::DUID_LDU1)) {
        Unit unit = expected(*v);
        for (const size_t start : LC_FIELDS)
            for (size_t cw = 0; cw < 4; cw++) {
                const size_t pos = fieldBit(start, (cw * 10) + cw);
                setBit(unit.data(), pos, !bitAt(unit.data(), pos));
            }

        CP25Data data;
        INFO(v->name);
        REQUIRE(data.decodeLDU1(unit.data()));
        CHECK(data.getSrcId() == v->src);
        CHECK(data.getEmergency() == v->emergency);
    }
}

TEST_CASE("BAAB-B B.10 voice receiver stimulus through the modem",
          "[p25][baab]")
{
    // HDU, LDU1, LDU2 (repeated), TDU: modulated at 48 kHz, decimated to
    // the demodulator's 24 kHz, every unit back as it was sent
    std::vector<const BaabVector *> call;
    call.push_back(select(10, Nid::DUID_HDU).at(0));
    for (size_t i = 0; i < 3; i++) {
        call.push_back(select(10, Nid::DUID_LDU1).at(0));
        call.push_back(select(10, Nid::DUID_LDU2).at(0));
    }
    call.push_back(select(10, Nid::DUID_TDU).at(0));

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
    mod.sendPreamble();
    for (const auto *v : call) {
        const Unit unit = expected(*v);
        mod.sendFrame(unit.data(), unitBytes(*v));
    }
    mod.sendPreamble();
    mod.stop();

    Demodulator dem;
    dem.init();
    std::vector<Unit> rx;
    std::vector<uint8_t> duids;
    for (size_t i = 0; i < wire.size(); i += 2) {
        if (dem.sample(wire[i], false)) {
            Unit unit = {};
            const auto &frame = dem.getFrame();
            std::copy(frame.begin(), frame.end(), unit.begin());
            rx.push_back(unit);
            duids.push_back(dem.getDuid());
        }
    }

    REQUIRE(rx.size() == call.size());
    for (size_t i = 0; i < call.size(); i++) {
        size_t first;
        const size_t bytes = unitBytes(*call[i]);
        const size_t errors = bitErrors(expected(*call[i]), rx[i], bytes,
                                        first);
        INFO(call[i]->name << ": " << errors << " bits differ, the first at "
                           << first);
        CHECK(duids[i] == call[i]->duid);
        CHECK(errors == 0);
    }
}
