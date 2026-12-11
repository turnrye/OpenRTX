/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <vector>

#include "drivers/baseband/dqpsk_cal_AK2365A.h"
#include "protocols/modem/DiffPhaseFrontEnd.hpp"
#include "protocols/modem/DqpskDemodulator.hpp"
#include "protocols/modem/MlseDetector.hpp"
#include "DqpskChannel.hpp"

using namespace Modem;

/*
 * The limits below are loose on purpose: the model of the receiver uses the
 * maths library, and no result may hang on its last bit. Each comment gives
 * what a run measured.
 */

static constexpr size_t BLOCK = 1440;       // Samples given at a time
static constexpr size_t BURST_BITS = 470;   // Bits of a burst
static constexpr size_t EDGE_BITS = 16;     // Not scored at each end
static constexpr size_t SETTLE_BITS = 4000; // Not scored at the start
static constexpr size_t MATCH_BITS = 256;   // Compared to find the delay
static constexpr long DELAY_RANGE = 3000;   // Delays tried, either way
static constexpr double NOISY = 17.0;       // Es/N0 of the noisy cases, dB

/* What a receiver gave for a channel */
struct reception {
    std::vector<int8_t> soft; // Soft bits
    int32_t offsetHz;         // Last carrier offset estimate
    size_t estimates;         // Number of estimates
    int32_t meanHz;           // Mean of the baseband at the end
    uint32_t bursts;          // Acquisitions
    bool locked;              // Locked at the end
};

static std::vector<uint8_t> randomBits(const size_t count, const uint32_t seed)
{
    std::mt19937 rng(seed);
    std::vector<uint8_t> bits(count);
    for (uint8_t &bit : bits)
        bit = rng() & 1;

    return bits;
}

static struct reception
receive(DqpskChannel &channel, const DqpskDemodulator::Timing timing,
        const struct dqpskCalibration &calibration = dqpskCal_AK2365A_model)
{
    std::vector<int16_t> baseband = channel.samples();
    std::vector<int8_t> block(DqpskDemodulator::softCapacity(BLOCK));
    struct reception result = {};
    DqpskDemodulator demodulator;

    demodulator.init(calibration, timing);
    for (size_t i = 0; (i + BLOCK) <= baseband.size(); i += BLOCK) {
        size_t count = demodulator.process(&baseband[i], BLOCK, block.data());
        result.soft.insert(result.soft.end(), block.begin(),
                           block.begin() + count);

        int32_t hz;
        if (demodulator.carrierOffset(hz)) {
            result.offsetHz = hz;
            result.estimates++;
        }
    }
    result.meanHz = demodulator.meanHz();
    result.bursts = demodulator.acquisitions();
    result.locked = demodulator.locked();
    demodulator.terminate();

    return result;
}

/* Bit errors of soft bits against what was sent, from a place in each */
static size_t countErrors(const std::vector<int8_t> &soft, const size_t at,
                          const std::vector<uint8_t> &bits, const size_t from,
                          const size_t count, const size_t limit)
{
    size_t errors = 0;
    for (size_t i = 0; (i < count) && (errors < limit); i++) {
        int8_t value = soft[at + i];
        if ((value == 0) || ((value > 0) != (bits[from + i] != 0)))
            errors++;
    }

    return errors;
}

/* Bit error rate of a continuous transmission, whatever the delay */
static double errorRate(const std::vector<int8_t> &soft,
                        const std::vector<uint8_t> &bits)
{
    if (soft.size() < (2 * SETTLE_BITS + DELAY_RANGE))
        return 1.0;

    long delay = 0;
    size_t fewest = MATCH_BITS;
    for (long d = -DELAY_RANGE; d < DELAY_RANGE; d++) {
        size_t errors = countErrors(soft, SETTLE_BITS + d, bits, SETTLE_BITS,
                                    MATCH_BITS, fewest);
        if (errors < fewest) {
            fewest = errors;
            delay = d;
        }
    }

    size_t count = bits.size() - SETTLE_BITS;
    if ((SETTLE_BITS + delay + count) > soft.size())
        count = soft.size() - SETTLE_BITS - delay;
    size_t errors = countErrors(soft, SETTLE_BITS + delay, bits, SETTLE_BITS,
                                count, count);

    return static_cast<double>(errors) / count;
}

/* Receive a continuous transmission of random bits */
static struct reception
continuous(const struct dqpskChannelSetup &setup, const size_t symbols,
           double &ber,
           const struct dqpskCalibration &calibration = dqpskCal_AK2365A_model)
{
    std::vector<uint8_t> bits = randomBits(2 * symbols, 3);
    DqpskChannel channel(setup);
    channel.transmit(bits);
    struct reception result =
        receive(channel, DqpskDemodulator::Timing::CONTINUOUS, calibration);
    ber = errorRate(result.soft, bits);

    return result;
}

static struct dqpskChannelSetup noisy()
{
    struct dqpskChannelSetup setup = DqpskChannel::clean();
    setup.noise = true;
    setup.esN0 = NOISY;
    setup.seed = 7;

    return setup;
}

TEST_CASE("Phase front end integrates the deviation", "[modem][dqpsk]")
{
    static constexpr size_t SAMPLES = 480;
    static constexpr int16_t DEVIATION = 1800; // Hz, at one Hz per LSB
    DiffPhaseFrontEnd frontEnd;
    std::vector<int16_t> in(SAMPLES, DEVIATION);
    std::vector<int32_t> phase(SAMPLES * DiffPhaseFrontEnd::INTERPOLATION);

    frontEnd.init(1 << 16, 48000);
    frontEnd.process(in.data(), in.size(), phase.data());

    /* A turn is 2^24: 1800 Hz for 100 samples at 144 kHz is 1.25 turns */
    size_t last = phase.size() - 1;
    uint32_t turned = static_cast<uint32_t>(phase[last])
                    - static_cast<uint32_t>(phase[last - 100]);
    double turns = static_cast<int32_t>(turned) / 16777216.0;
    REQUIRE(turns > 1.24);
    REQUIRE(turns < 1.26);
}

TEST_CASE("Detector finds the symbols its table was made of", "[modem][dqpsk]")
{
    static constexpr size_t SYMBOLS = 600;
    static constexpr size_t SPAN = 5;  // Symbols of a pattern
    static constexpr size_t AHEAD = 2; // Of them, after the observed one
    std::mt19937 rng(11);
    std::vector<uint8_t> sent(SYMBOLS);
    for (uint8_t &symbol : sent)
        symbol = rng() & 3;

    MlseDetector detector;
    detector.init(dqpskCal_AK2365A_model.table);
    detector.setAdaptation(false);

    size_t checked = 0;
    size_t wrong = 0;
    uint32_t residual = 0;
    for (size_t n = SPAN - 1; n < SYMBOLS; n++) {
        uint16_t pattern = 0;
        for (size_t i = 0; i < SPAN; i++)
            pattern = static_cast<uint16_t>((pattern << 2)
                                            | sent[n - (SPAN - 1) + i]);

        struct mlseSymbol out;
        const int16_t *expected = &dqpskCal_AK2365A_model.table[2 * pattern];
        if (!detector.step(expected[0], expected[1], out))
            continue;

        /* Past the start, where the detector knows nothing of the past */
        if (n < (2 * MlseDetector::LATENCY + SPAN))
            continue;
        checked++;
        if (out.symbol != sent[n - AHEAD - MlseDetector::LATENCY])
            wrong++;
        residual += out.residual;
    }
    detector.terminate();

    REQUIRE(checked > 500);
    REQUIRE(wrong == 0);
    REQUIRE(residual == 0);
}

TEST_CASE("DQPSK demodulator receives a clean signal", "[modem][dqpsk]")
{
    double ber;
    struct reception result = continuous(DqpskChannel::clean(), 18000, ber);

    /* Measured: 6.5e-4, which the receive filter leaves */
    REQUIRE(result.locked);
    REQUIRE(ber < 3e-3);
}

TEST_CASE("DQPSK demodulator receives a noisy signal", "[modem][dqpsk]")
{
    double ber;
    struct reception result = continuous(noisy(), 18000, ber);

    /* Measured: 8.2e-3 */
    REQUIRE(result.locked);
    REQUIRE(ber < 2e-2);
}

TEST_CASE("DQPSK demodulator measures the carrier offset", "[modem][dqpsk]")
{
    static constexpr double OFFSET = 400.0;
    struct dqpskChannelSetup setup = noisy();
    double ber;

    SECTION("above")
    {
        /* Measured: 1.5e-2 and 315 Hz */
        setup.carrierHz = OFFSET;
        struct reception result = continuous(setup, 27000, ber);
        REQUIRE(ber < 4e-2);
        REQUIRE(result.estimates > 0);
        REQUIRE(result.offsetHz > 200);
        REQUIRE(result.offsetHz < 550);
    }

    SECTION("below")
    {
        /* Measured: 1.2e-2 and -319 Hz */
        setup.carrierHz = -OFFSET;
        struct reception result = continuous(setup, 27000, ber);
        REQUIRE(ber < 4e-2);
        REQUIRE(result.estimates > 0);
        REQUIRE(result.offsetHz < -200);
        REQUIRE(result.offsetHz > -550);
    }

    SECTION("scaled by the gain of the calibration")
    {
        static constexpr uint16_t DOUBLE_Q8 = 512;
        struct dqpskCalibration doubled = dqpskCal_AK2365A_model;
        doubled.offsetGainQ8 = DOUBLE_Q8;
        setup.carrierHz = -OFFSET;
        struct reception plain = continuous(setup, 27000, ber);
        struct reception scaled = continuous(setup, 27000, ber, doubled);
        REQUIRE(plain.estimates > 0);
        REQUIRE(scaled.estimates == plain.estimates);
        REQUIRE(scaled.offsetHz == (2 * plain.offsetHz));
    }
}

TEST_CASE("DQPSK demodulator tells a detector bias from a carrier offset",
          "[modem][dqpsk]")
{
    static constexpr double BIAS = 4500.0;
    struct dqpskChannelSetup setup = noisy();
    setup.biasHz = BIAS;
    double ber;
    struct reception result = continuous(setup, 27000, ber);

    /* Measured: 8.4e-3, a mean of 4664 Hz and an offset of -19 Hz */
    REQUIRE(ber < 2e-2);
    REQUIRE(result.meanHz > 4000);
    REQUIRE(result.meanHz < 5000);
    REQUIRE(result.estimates > 0);
    REQUIRE(std::abs(result.offsetHz) < 150);
}

TEST_CASE("DQPSK demodulator bears an error of the baseband gain",
          "[modem][dqpsk]")
{
    struct dqpskChannelSetup setup = noisy();
    double ber;

    SECTION("larger")
    {
        /* Measured: 7.7e-3 */
        setup.fullScaleHz = 18000.0;
        continuous(setup, 18000, ber);
        REQUIRE(ber < 2.5e-2);
    }

    SECTION("smaller")
    {
        /* Measured: 1.5e-2 */
        setup.fullScaleHz = 23000.0;
        continuous(setup, 18000, ber);
        REQUIRE(ber < 4e-2);
    }
}

TEST_CASE("DQPSK demodulator does not lock to noise", "[modem][dqpsk]")
{
    DqpskChannel channel(noisy());
    channel.idle(18000);

    SECTION("continuous")
    {
        struct reception result = receive(channel,
                                          DqpskDemodulator::Timing::CONTINUOUS);
        REQUIRE_FALSE(result.locked);

        // Time goes on for who reads the soft bits, with bits of no value
        REQUIRE_FALSE(result.soft.empty());
        REQUIRE(std::all_of(result.soft.begin(), result.soft.end(),
                            [](const int8_t bit) { return bit == 0; }));
    }

    SECTION("bursts")
    {
        struct reception result = receive(channel,
                                          DqpskDemodulator::Timing::BURST);
        REQUIRE(result.bursts == 0);
    }
}

TEST_CASE("DQPSK demodulator finds bursts", "[modem][dqpsk]")
{
    static constexpr size_t BURSTS = 24;
    static constexpr size_t SLOT_GAP = 20; // Symbols between two bursts
    static constexpr size_t SLOT = 255;    // Symbols of a time slot
    static constexpr size_t MOST_ERRORS = 24;
    struct dqpskChannelSetup setup = noisy();
    size_t fewestFound = BURSTS;

    SECTION("on frequency")
    {
        /* Measured: all found, 1.1 % of their bits wrong */
    }

    SECTION("off frequency, with a detector bias")
    {
        /* Measured: all but one found */
        setup.carrierHz = 300.0;
        setup.biasHz = -3000.0;
        fewestFound = BURSTS - 3;
    }

    /* Bursts in a row, as a call set-up, and one slot in four, as speech */
    DqpskChannel channel(setup);
    std::vector<std::vector<uint8_t>> sent;
    channel.idle(9000);
    for (size_t k = 0; k < BURSTS; k++) {
        sent.push_back(randomBits(BURST_BITS, 100 + k));
        channel.transmit(sent.back());
        channel.idle(SLOT_GAP + (((k % 4) == 3) ? (3 * SLOT) : 0));
    }
    channel.idle(2000);

    struct reception result = receive(channel, DqpskDemodulator::Timing::BURST);

    /* Each burst is in the soft bits, in order, erasures in between */
    const size_t scored = BURST_BITS - 2 * EDGE_BITS;
    size_t found = 0;
    size_t from = 0;
    for (const std::vector<uint8_t> &bits : sent) {
        for (size_t at = from; (at + BURST_BITS) <= result.soft.size(); at++) {
            size_t errors = countErrors(result.soft, at + EDGE_BITS, bits,
                                        EDGE_BITS, scored, MOST_ERRORS + 1);
            if (errors <= MOST_ERRORS) {
                found++;
                from = at + BURST_BITS;
                break;
            }
        }
    }

    REQUIRE(found >= fewestFound);
    REQUIRE(result.bursts <= BURSTS);
}

TEST_CASE("DQPSK demodulator starts again after a reset", "[modem][dqpsk]")
{
    static constexpr size_t SYMBOLS = 9000;
    std::vector<uint8_t> bits = randomBits(2 * SYMBOLS, 5);
    DqpskChannel channel(DqpskChannel::clean());
    channel.transmit(bits);
    std::vector<int16_t> baseband = channel.samples();
    std::vector<int8_t> block(DqpskDemodulator::softCapacity(BLOCK));
    DqpskDemodulator demodulator;

    demodulator.init(dqpskCal_AK2365A_model,
                     DqpskDemodulator::Timing::CONTINUOUS);

    /* The same signal twice, the second time from another sample */
    for (size_t pass = 0; pass < 2; pass++) {
        std::vector<int8_t> soft;
        for (size_t i = 5 * pass; (i + BLOCK) <= baseband.size(); i += BLOCK) {
            size_t count = demodulator.process(&baseband[i], BLOCK,
                                               block.data());
            soft.insert(soft.end(), block.begin(), block.begin() + count);
        }
        REQUIRE(demodulator.locked());
        REQUIRE(errorRate(soft, bits) < 3e-3);

        demodulator.reset();
        REQUIRE_FALSE(demodulator.locked());
    }
    REQUIRE(demodulator.acquisitions() == 2);
    demodulator.terminate();
}
