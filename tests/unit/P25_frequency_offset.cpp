/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <cstdlib>
#include <vector>

#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/modem/Demodulator.hpp"
#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/Nid.hpp"

using namespace P25;

/// A made-up NAC.
static constexpr uint16_t NAC = 0x293;

/// Modulator samples per demodulator sample: 48 kHz to 24 kHz.
static constexpr size_t DECIMATION = 2;

/// Steady +3 level of the modulator, in counts: 1800 Hz.
static constexpr int32_t LEVEL = 8000;

/// Outer symbol deviation, in Hz.
static constexpr int32_t OUTER_HZ = 1800;

/**
 * A stream of LDUs of pseudo-random bits.
 */
static std::vector<int16_t> transmit(const size_t units)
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
    mod.setLevel(LEVEL);
    REQUIRE(mod.start());
    mod.sendPreamble();

    uint32_t rng = 1;
    std::vector<uint8_t> unit(Nid::frameBytes(Nid::DUID_LDU1));
    for (size_t n = 0; n < units; n++) {
        for (auto &b : unit) {
            rng = 0x41C64E6D * rng + 0x3039;
            b = static_cast<uint8_t>(rng >> 16);
        }
        for (size_t i = 0; i < FS_SYNC_BYTES.size(); i++)
            unit[i] = FS_SYNC_BYTES[i];
        uint8_t nid[Nid::BYTES];
        Nid::encode(NAC, Nid::DUID_LDU1, nid);
        Nid::toFrame(nid, unit.data());
        mod.sendFrame(unit.data(), unit.size());
    }

    mod.sendPreamble();
    mod.stop();
    return wire;
}

/**
 * Demodulate a stream shifted by a DC, read the offset at the last unit.
 */
static int32_t offsetWith(const std::vector<int16_t> &wire, const int32_t dc,
                          const bool invert)
{
    Demodulator dem;
    dem.init();
    int32_t offset = 0;
    size_t units = 0;
    for (size_t i = 0; i < wire.size(); i += DECIMATION) {
        const int32_t s = invert ? -wire[i] : wire[i];
        if (dem.sample(static_cast<int16_t>(s + dc), invert)) {
            dem.getFrame();
            units += 1;
            offset = dem.frequencyOffset();
        }
    }

    REQUIRE(units > 10);
    return offset;
}

TEST_CASE("P25 demodulator estimates the frequency offset", "[p25][trunking]")
{
    const std::vector<int16_t> wire = transmit(30);

    for (const bool invert : { false, true }) {
        INFO("inverted " << invert);
        REQUIRE(std::abs(offsetWith(wire, 0, invert)) < 30);

        // A sixth of the outer level is 300 Hz
        const int32_t dc = LEVEL / 6;
        const int32_t up = offsetWith(wire, invert ? -dc : dc, invert);
        REQUIRE(up > (OUTER_HZ / 6) * 9 / 10);
        REQUIRE(up < (OUTER_HZ / 6) * 11 / 10);

        const int32_t down = offsetWith(wire, invert ? dc : -dc, invert);
        REQUIRE(std::abs(up + down) < 30);
    }
}
