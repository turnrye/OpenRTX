/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "protocols/M17/Constants.hpp"
#include "protocols/M17/DSP.hpp"
#include "protocols/M17/Modulator.hpp"
#include "protocols/P25/modem/Constants.hpp"
#include "protocols/P25/modem/DSP.hpp"
#include "protocols/P25/modem/Modulator.hpp"

static constexpr size_t SAMPLES_PER_SYMBOL = 10;
static constexpr float M17_GAIN = 23000.0f;
static constexpr const char *M17_OUTPUT = "/tmp/m17_output.raw";

/* The dibit to symbol map both modes share: 01, 00, 10, 11. */
static int8_t symbolOf(const uint8_t dibit)
{
    static constexpr int8_t MAP[] = { +1, +3, -1, -3 };
    return MAP[dibit & 0x03];
}

/* The symbols of a block of bytes, most significant dibit first. */
static void appendBytes(std::vector<int8_t> &symbols, const uint8_t *data,
                        const size_t bytes)
{
    for (size_t i = 0; i < bytes; i++) {
        for (int shift = 6; shift >= 0; shift -= 2)
            symbols.push_back(symbolOf(data[i] >> shift));
    }
}

/* A pattern repeated over a number of symbols, as a preamble is. */
static void appendPattern(std::vector<int8_t> &symbols, const int8_t *pattern,
                          const size_t length, const size_t count)
{
    for (size_t i = 0; i < count; i++)
        symbols.push_back(pattern[i % length]);
}

/*
 * What a 4FSK modulator has to put out for a symbol stream: one impulse per
 * symbol, scaled, through the pulse shaping filter, turned over if asked,
 * limited to sixteen bits.
 */
template <size_t N>
static std::vector<int16_t> shape(const std::vector<int8_t> &symbols,
                                  const std::array<float, N> &taps,
                                  const float gain, const bool invert)
{
    std::vector<double> impulses(symbols.size() * SAMPLES_PER_SYMBOL, 0.0);
    for (size_t i = 0; i < symbols.size(); i++)
        impulses[i * SAMPLES_PER_SYMBOL] = symbols[i] * gain;

    std::vector<int16_t> out(impulses.size());
    for (size_t n = 0; n < impulses.size(); n++) {
        double acc = 0.0;
        for (size_t k = 0; (k < N) && (k <= n); k++)
            acc += taps[k] * impulses[n - k];
        if (invert)
            acc = -acc;
        if (acc > 32767.0)
            acc = 32767.0;
        if (acc < -32768.0)
            acc = -32768.0;
        out[n] = static_cast<int16_t>(acc);
    }

    return out;
}

/* Largest difference between two sample streams of the same length. */
static int maxDifference(const std::vector<int16_t> &a,
                         const std::vector<int16_t> &b)
{
    REQUIRE(a.size() == b.size());

    int worst = 0;
    for (size_t i = 0; i < a.size(); i++) {
        int diff = std::abs(a[i] - b[i]);
        if (diff > worst)
            worst = diff;
    }

    return worst;
}

static std::vector<uint8_t> payload(const size_t bytes, uint32_t seed)
{
    std::vector<uint8_t> data(bytes);
    for (auto &b : data) {
        seed = 0x41C64E6D * seed + 0x3039;
        b = static_cast<uint8_t>(seed >> 16);
    }

    return data;
}

/* The baseband the emulator's M17 modulator wrote for one transmission. */
static std::vector<int16_t> m17Transmit(const std::vector<M17::frame_t> &frames,
                                        const bool invert)
{
    remove(M17_OUTPUT);

    M17::Modulator mod;
    mod.init();
    mod.invertPhase(invert);
    REQUIRE(mod.start());
    mod.sendPreamble();
    for (const auto &frame : frames)
        mod.sendFrame(frame);
    mod.stop();

    std::vector<int16_t> wire;
    FILE *file = fopen(M17_OUTPUT, "rb");
    REQUIRE(file != nullptr);
    int16_t sample;
    while (fread(&sample, sizeof(sample), 1, file) == 1)
        wire.push_back(sample);
    fclose(file);
    remove(M17_OUTPUT);

    return wire;
}

static void collect(const int16_t *samples, size_t count, void *context)
{
    auto &out = *static_cast<std::vector<int16_t> *>(context);
    out.insert(out.end(), samples, samples + count);
}

TEST_CASE("M17 modulator shapes a preamble and its frames with the RRC",
          "[m17][modulator]")
{
    // One transmission per process: the M17 shaping filter keeps its state
    std::vector<M17::frame_t> frames(2);
    for (size_t i = 0; i < frames.size(); i++) {
        auto data = payload(frames[i].size(), 17 + i);
        std::copy(data.begin(), data.end(), frames[i].begin());
    }

    static constexpr int8_t PREAMBLE[] = { +3, -3 };
    std::vector<int8_t> symbols;
    appendPattern(symbols, PREAMBLE, 2, 4 * M17::FRAME_SYMBOLS);
    for (const auto &frame : frames)
        appendBytes(symbols, frame.data(), frame.size());

    auto wire = m17Transmit(frames, true);
    auto expected = shape(symbols, M17::rrc_taps_48k, M17_GAIN, true);
    REQUIRE(wire.size() == symbols.size() * SAMPLES_PER_SYMBOL);
    REQUIRE(maxDifference(wire, expected) <= 1);
}

/* A P25 transmission through the modulator's sample sink. */
static std::vector<int16_t> p25Transmit(const int8_t *pattern,
                                        const size_t length, const size_t count,
                                        const std::vector<uint8_t> &unit,
                                        const float level, const bool invert)
{
    std::vector<int16_t> wire;
    P25::Modulator mod;
    mod.init();
    mod.invertPhase(invert);
    mod.setLevel(level);
    mod.setSampleSink(collect, &wire);
    REQUIRE(mod.start());
    mod.sendPreamble(pattern, length, count);
    mod.sendFrame(unit.data(), unit.size());
    mod.stop();

    return wire;
}

/* The symbols of that transmission, its last chunk padded out with +-3. */
static std::vector<int8_t> p25Symbols(const int8_t *pattern,
                                      const size_t length, const size_t count,
                                      const std::vector<uint8_t> &unit)
{
    std::vector<int8_t> symbols;
    appendPattern(symbols, pattern, length, count);
    appendBytes(symbols, unit.data(), unit.size());
    while ((symbols.size() % P25::Modulator::CHUNK_SYMBOLS) != 0) {
        size_t pending = symbols.size() % P25::Modulator::CHUNK_SYMBOLS;
        symbols.push_back((pending & 1) ? -3 : +3);
    }

    return symbols;
}

TEST_CASE("P25 modulator shapes a preamble and a unit with its pulse",
          "[p25][modulator]")
{
    static constexpr float LEVEL = 16000.0f;
    static constexpr float GAIN = LEVEL * SAMPLES_PER_SYMBOL / 3.0f;
    auto unit = payload(P25::FRAME_BYTES, 25);

    SECTION("Kenwood preamble, upright")
    {
        auto pattern = P25::Modulator::PREAMBLE_KENWOOD;
        auto wire = p25Transmit(pattern, 4, 576, unit, LEVEL, false);
        auto expected = shape(p25Symbols(pattern, 4, 576, unit),
                              P25::tx_pulse_48k, GAIN, false);
        REQUIRE(maxDifference(wire, expected) <= 1);
    }

    SECTION("TIA preamble, inverted")
    {
        auto pattern = P25::Modulator::PREAMBLE_TIA;
        auto wire = p25Transmit(pattern, 2, 1020, unit, LEVEL, true);
        auto expected = shape(p25Symbols(pattern, 2, 1020, unit),
                              P25::tx_pulse_48k, GAIN, true);
        REQUIRE(maxDifference(wire, expected) <= 1);
    }

    SECTION("A level past full scale is limited, never wrapped")
    {
        static constexpr float HOT = 40000.0f;
        auto pattern = P25::Modulator::PREAMBLE_TIA;
        auto wire = p25Transmit(pattern, 2, 576, unit, HOT, false);
        auto expected = shape(p25Symbols(pattern, 2, 576, unit),
                              P25::tx_pulse_48k,
                              HOT * SAMPLES_PER_SYMBOL / 3.0f, false);
        REQUIRE(maxDifference(wire, expected) <= 1);

        int peak = 0;
        for (auto s : wire)
            peak = std::max(peak, std::abs(static_cast<int>(s)));
        REQUIRE(peak >= 32767);
    }
}
