/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "protocols/DMR/Bits.hpp"
#include "protocols/DMR/BlockCoding.hpp"
#include "protocols/DMR/BurstDecoder.hpp"
#include "protocols/DMR/BurstFields.hpp"
#include "protocols/DMR/Constants.hpp"
#include "protocols/DMR/Fec.hpp"
#include "protocols/DMR/Trellis.hpp"

/*
 * The coding of the software DMR baseband: its error control codes, the
 * rate 3/4 trellis, and whole bursts against the OAT generators', written
 * from the ETSI tables independently of the firmware.
 */

using namespace DMR;
using Bytes = std::vector<uint8_t>;

static constexpr uint8_t COLOR_CODE = 1;

static Bytes fromHex(const std::string &hex)
{
    Bytes out;
    for (size_t i = 0; (i + 1) < hex.size(); i += 2)
        out.push_back(std::stoul(hex.substr(i, 2), nullptr, 16));

    return out;
}

/**
 * Flip an information bit of a burst, 0 to 195, around its centre.
 */
static void flipInfoBit(uint8_t *burst, size_t bit)
{
    if (bit >= 98)
        bit += 68;

    setBit(burst, bit, !getBit(burst, bit));
}

/**
 * A line of the OAT vectors.
 */
struct Vector {
    char kind;
    int value;
    Bytes burst;
    Bytes content;
};

static std::vector<Vector> loadVectors()
{
    std::ifstream file(ASSET_DIR "/DMR_oat_bursts.txt");
    REQUIRE(file.is_open());

    std::vector<Vector> vectors;
    std::string line;
    while (std::getline(file, line)) {
        if (line.empty() || (line[0] == '#'))
            continue;

        std::istringstream in(line);
        Vector v;
        std::string first;
        std::string second;
        in >> v.kind;
        if (v.kind == 'E') {
            in >> first;
            v.value = 0;
            v.content = fromHex(first);
        } else {
            in >> v.value >> first >> second;
            v.burst = fromHex(first);
            v.content = fromHex(second);
        }

        vectors.push_back(v);
    }

    return vectors;
}

TEST_CASE("DMR Golay (20,8) corrects 3 errors", "[dmr][soft][fec]")
{
    for (unsigned d = 0; d < 256; d++) {
        const uint32_t code = golay2087Encode(d);
        uint8_t out = 0;

        REQUIRE(golay2087Decode(code, &out) == 0);
        REQUIRE(out == d);

        const uint32_t hit = code ^ (1u << (d % 20)) ^ (1u << ((d + 7) % 20))
                           ^ (1u << ((d + 13) % 20));
        REQUIRE(golay2087Decode(hit, &out) == 3);
        REQUIRE(out == d);
    }
}

TEST_CASE("DMR QR (16,7) corrects 2 errors", "[dmr][soft][fec]")
{
    for (unsigned d = 0; d < 128; d++) {
        const uint16_t code = qr1676Encode(d);
        uint8_t out = 0;

        REQUIRE(qr1676Decode(code, &out) == 0);
        REQUIRE(out == d);

        const uint16_t hit = code ^ (1u << (d % 16)) ^ (1u << ((d + 5) % 16));
        REQUIRE(qr1676Decode(hit, &out) == 2);
        REQUIRE(out == d);
    }
}

TEST_CASE("DMR TACT Hamming (7,4) corrects 1 error", "[dmr][soft][fec]")
{
    for (unsigned d = 0; d < 16; d++) {
        const uint8_t code = hamming743Encode(d);
        REQUIRE(hamming743Decode(code) == d);

        for (unsigned b = 0; b < 7; b++)
            REQUIRE(hamming743Decode(code ^ (1u << b)) == d);
    }
}

TEST_CASE("DMR BPTC (196,96) round trip and corrections", "[dmr][soft][fec]")
{
    srand(196);

    for (int n = 0; n < 200; n++) {
        uint8_t data[INFO_BYTES];
        for (auto &octet : data)
            octet = rand();

        uint8_t burst[BURST_BYTES] = {};
        bptc19696Encode(data, burst);

        uint8_t out[INFO_BYTES];
        REQUIRE(bptc19696Decode(burst, out) == 0);
        REQUIRE(memcmp(out, data, INFO_BYTES) == 0);

        // Two errors anywhere in the block are corrected
        flipInfoBit(burst, rand() % 196);
        flipInfoBit(burst, rand() % 196);
        bptc19696Decode(burst, out);
        REQUIRE(memcmp(out, data, INFO_BYTES) == 0);
    }
}

TEST_CASE("DMR embedded LC round trip and checksum", "[dmr][soft][fec]")
{
    const uint8_t lc[LC_BYTES] = {
        0x00, 0x00, 0x00, 0x2F, 0x4D, 0x62, 0x2F, 0x4D, 0x61,
    };
    uint8_t coded[16];
    uint8_t out[LC_BYTES];

    embeddedLcEncode(lc, coded);
    REQUIRE(embeddedLcDecode(coded, out) == 0);
    REQUIRE(memcmp(out, lc, LC_BYTES) == 0);

    // One error per row is corrected
    coded[0] ^= 0x80;
    REQUIRE(embeddedLcDecode(coded, out) == 0);
    REQUIRE(memcmp(out, lc, LC_BYTES) == 0);

    // Two errors in a row are not, and are caught
    embeddedLcEncode(lc, coded);
    setBit(coded, 0, !getBit(coded, 0));
    setBit(coded, 8, !getBit(coded, 8));
    REQUIRE(embeddedLcDecode(coded, out) == -EBADMSG);

    // The checksum is the octets summed, modulo 31
    REQUIRE(crc5(lc) == ((0x2F + 0x4D + 0x62 + 0x2F + 0x4D + 0x61) % 31));
}

TEST_CASE("DMR rate 3/4 trellis round trip and corrections",
          "[dmr][soft][trellis]")
{
    srand(34);

    for (int n = 0; n < 200; n++) {
        uint8_t data[Trellis::DATA_BYTES];
        for (auto &octet : data)
            octet = rand();

        uint8_t burst[BURST_BYTES] = {};
        Trellis::encode(data, burst);

        uint8_t out[Trellis::DATA_BYTES];
        REQUIRE(Trellis::decode(burst, out) == 0);
        REQUIRE(memcmp(out, data, sizeof(data)) == 0);

        // A bit error is always corrected
        flipInfoBit(burst, rand() % 196);
        REQUIRE(Trellis::decode(burst, out) == 1);
        REQUIRE(memcmp(out, data, sizeof(data)) == 0);
    }
}

TEST_CASE("DMR rate 3/4 trellis leaves the other bits alone",
          "[dmr][soft][trellis]")
{
    uint8_t data[Trellis::DATA_BYTES] = {};
    uint8_t burst[BURST_BYTES];
    memset(burst, 0xFF, sizeof(burst));

    Trellis::encode(data, burst);
    for (size_t bit = 98; bit < 166; bit++)
        REQUIRE(getBit(burst, bit));
}

TEST_CASE("DMR data bursts decode as the OAT generators code them",
          "[dmr][soft][oat]")
{
    for (const Vector &v : loadVectors()) {
        if (v.kind != 'D')
            continue;

        INFO("data type " << v.value);

        uint8_t cc;
        uint8_t dataType;
        REQUIRE(getSlotType(v.burst.data(), &cc, &dataType) == 0);
        REQUIRE(cc == COLOR_CODE);
        REQUIRE(dataType == v.value);
        REQUIRE(getSync(v.burst.data()) == MS_DATA_SYNC);

        uint8_t content[24];
        size_t length;
        REQUIRE(decodeBlock(dataType, v.burst.data(), content, &length) == 0);
        REQUIRE(Bytes(content, content + length) == v.content);
    }
}

TEST_CASE("DMR data bursts build bit for bit as the OAT generators",
          "[dmr][soft][oat]")
{
    for (const Vector &v : loadVectors()) {
        if (v.kind != 'D')
            continue;

        INFO("data type " << v.value);

        // A CSBK's CRC is the baseband's to fill
        uint8_t content[24] = {};
        memcpy(content, v.content.data(), v.content.size());

        uint8_t burst[BURST_BYTES];
        REQUIRE(
            buildDataBurst(v.value, content, COLOR_CODE, MS_DATA_SYNC, burst)
            == 0);
        REQUIRE(Bytes(burst, burst + BURST_BYTES) == v.burst);
    }
}

TEST_CASE("DMR voice bursts give the OAT generators' embedded LCs",
          "[dmr][soft][oat]")
{
    BurstDecoder decoder;
    std::array<struct dmrBurst, BurstDecoder::MAX_BURSTS> out;
    Bytes lastLc;
    size_t lcs = 0;

    for (const Vector &v : loadVectors()) {
        switch (v.kind) {
            case 'V': {
                const SyncKind sync = (v.value == 0) ? SyncKind::VOICE :
                                                       SyncKind::NONE;
                if (v.value == 0)
                    REQUIRE(getSync(v.burst.data()) == MS_VOICE_SYNC);

                const size_t n = decoder.decode(v.burst.data(), sync,
                                                DMR_SYNC_MS, DMR_SLOT_UNKNOWN,
                                                true, out);
                REQUIRE(n >= 1);

                // Burst A has a sync in place of the EMB
                if (v.value != 0)
                    REQUIRE(out[0].colorCode == COLOR_CODE);
                if (n == 2) {
                    REQUIRE(out[1].kind == DMR_BURST_EMBEDDED_LC);
                    lastLc = Bytes(out[1].data, out[1].data + LC_BYTES);
                }
                break;
            }

            case 'E':
                REQUIRE(lastLc == v.content);
                lastLc.clear();
                lcs++;
                break;

            default:
                break;
        }
    }

    // The call's LC, a talker alias header and a position
    REQUIRE(lcs == 3);
}

TEST_CASE("DMR voice bursts build bit for bit as the OAT generators",
          "[dmr][soft][oat]")
{
    // OAT fills the voice payload with the same bits in every burst
    std::vector<Vector> vectors = loadVectors();
    uint8_t payload[VOICE_BYTES];
    for (const Vector &v : vectors) {
        if (v.kind == 'V') {
            getVoice(v.burst.data(), payload);
            break;
        }
    }

    Bytes lc;
    std::vector<Bytes> superframe;
    size_t checked = 0;
    for (const Vector &v : vectors) {
        if (v.kind == 'E')
            lc = v.content;

        if (v.kind != 'V')
            continue;

        superframe.push_back(v.burst);
        if (superframe.size() < 6)
            continue;

        uint8_t coded[16];
        embeddedLcEncode(lc.data(), coded);
        for (size_t i = 0; i < superframe.size(); i++) {
            uint8_t burst[BURST_BYTES];
            buildVoiceBurst(burst, i, COLOR_CODE, MS_VOICE_SYNC, coded,
                            payload);
            REQUIRE(Bytes(burst, burst + BURST_BYTES) == superframe[i]);
        }

        superframe.clear();
        checked++;
    }

    REQUIRE(checked == 3);
}
