/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * P25 CQPSK (simulcast, LSM) reception through an FM discriminator, on a
 * synthetic signal: the CQPSK modulator of TIA-102.BAAA-A section 9, a
 * two-ray simulcast channel and an FM receiver model. Off-air captures
 * cannot be committed; this is their regression stand-in.
 */

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdio>
#include <vector>

#include "protocols/P25/modem/Demodulator.hpp"
#include "P25CqpskSignal.hpp"

using namespace P25;
using namespace P25CqpskSignal;

static constexpr size_t NUM_FRAMES = 24;
static constexpr uint32_t FRAME_SEED = 0x2E5C;

/*
 * The simulcast channel the receive tests run on: a second transmitter
 * 30 us later at half the amplitude, 3 Hz apart, with noise 25 dB below
 * the carrier. Its phase interference puts clicks in the discriminator
 * output, as off air.
 */
static Channel simulcastChannel()
{
    Channel channel;
    channel.echoDelay = 30.0e-6f;
    channel.echoGain = 0.5f;
    channel.echoOffset = 3.0f;
    channel.noiseRms = 0.056f;
    channel.seed = 7;
    return channel;
}

/*
 * A frame counts as recovered within MAX_BIT_ERRORS of its 1728 bits, a
 * load the voice and link control FEC carries.
 */
static constexpr size_t MAX_BIT_ERRORS = 8;

static size_t bitErrors(const frame_t &a, const frame_t &b)
{
    size_t errors = 0;
    for (size_t i = 0; i < a.size(); i++)
        errors += __builtin_popcount(a[i] ^ b[i]);

    return errors;
}

static size_t framesRecovered(const std::vector<int16_t> &baseband,
                              const std::vector<frame_t> &frames)
{
    Demodulator dem;
    dem.init();

    size_t recovered = 0;
    size_t next = 0;
    for (int16_t sample : baseband) {
        if (dem.sample(sample) == false)
            continue;

        const frame_t &frame = dem.getFrame();
        for (size_t i = next; i < frames.size(); i++) {
            if (bitErrors(frame, frames[i]) <= MAX_BIT_ERRORS) {
                recovered += 1;
                next = i + 1;
                break;
            }
        }
    }

    return recovered;
}

TEST_CASE("P25 CQPSK signal: differential detection recovers the symbols",
          "[p25][cqpsk]")
{
    const auto frames = lduFrames(NUM_FRAMES, FRAME_SEED);
    const auto sym = symbols(frames);
    const auto iq = modulate(sym);

    REQUIRE(differentialDetect(iq, sym.size()) == sym);
}

TEST_CASE("P25 CQPSK signal: the discriminator integrates to the symbol "
          "phase steps",
          "[p25][cqpsk]")
{
    const auto frames = lduFrames(2, FRAME_SEED);
    const auto sym = symbols(frames, 64);
    Receiver receiver;
    const auto rx = discriminate(modulate(sym), receiver);

    /*
     * Integrated over a symbol, the discriminator gives the symbol's phase
     * step (45 degrees = 3000 Hz in a 24 kHz sample, times the scale)
     * once the step is brought back into +-180 degrees: the clicks of the
     * envelope dips only add whole turns.
     */
    const float turn = RX_RATE * receiver.scale;
    const float unit = turn / 8.0f;
    const size_t perSymbol = RX_RATE / SYMBOL_RATE;
    size_t start = firstCentre() / (IQ_RATE / RX_RATE);
    size_t wrapped = 0;

    for (size_t k = 1; k < sym.size(); k++) {
        float sum = 0.0f;
        for (size_t i = 0; i < perSymbol; i++)
            sum += rx[start + i];
        start += perSymbol;

        const float folded = sum - turn * std::round(sum / turn);
        if (folded != sum)
            wrapped += 1;

        INFO("symbol " << k);
        REQUIRE(std::fabs(folded - sym[k] * unit) < (0.05f * unit));
    }

    // The test signal has phase wraps for the fold to remove.
    REQUIRE(wrapped > 0);
}

TEST_CASE("P25 CQPSK receive, simulcast channel", "[p25][cqpsk]")
{
    const auto frames = lduFrames(NUM_FRAMES, FRAME_SEED);
    const auto iq = transmit(modulate(symbols(frames)), simulcastChannel());

    SECTION("Ideal discriminator")
    {
        Receiver receiver;
        const size_t got = framesRecovered(discriminate(iq, receiver), frames);
        printf("CQPSK simulcast, ideal discriminator: %zu of %zu frames\n", got,
               frames.size());
    }

    SECTION("Discriminator with a 3.5 kHz audio low pass")
    {
        Receiver receiver;
        receiver.audioLowPass = true;
        const size_t got = framesRecovered(discriminate(iq, receiver), frames);
        printf("CQPSK simulcast, 3.5 kHz audio: %zu of %zu frames\n", got,
               frames.size());
    }
}
