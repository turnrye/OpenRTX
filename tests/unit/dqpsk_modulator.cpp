/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <complex>
#include <cstdint>
#include <vector>

#include "protocols/modem/DqpskModulator.hpp"

using Modem::DqpskModulator;
using cplx = std::complex<double>;

static constexpr double PI = 3.14159265358979323846;
static constexpr double ROLLOFF = 0.35;
static constexpr size_t SYMBOLS = 3000;
static constexpr size_t TAIL = 30;       // symbols without carrier after them
static constexpr int FILTER_SYMBOLS = 6; // either side, of the test's filter
static constexpr double STEP[4] = { PI / 4, 3 * PI / 4, -PI / 4, -3 * PI / 4 };

static std::vector<uint8_t> randomBits(const size_t count, uint32_t seed)
{
    std::vector<uint8_t> bits(count);
    for (auto &bit : bits) {
        seed ^= seed << 13;
        seed ^= seed >> 17;
        seed ^= seed << 5;
        bit = seed & 1;
    }

    return bits;
}

static double rootRaisedCosine(const double t)
{
    const double a = ROLLOFF;
    if (std::fabs(t) < 1e-9)
        return 1.0 - a + 4.0 * a / PI;
    if (std::fabs(std::fabs(t) - 1.0 / (4.0 * a)) < 1e-9)
        return a / std::sqrt(2.0)
             * ((1.0 + 2.0 / PI) * std::sin(PI / (4.0 * a))
                + (1.0 - 2.0 / PI) * std::cos(PI / (4.0 * a)));

    return (std::sin(PI * t * (1.0 - a))
            + 4.0 * a * t * std::cos(PI * t * (1.0 + a)))
         / (PI * t * (1.0 - 16.0 * a * a * t * t));
}

// The modulator's signal for some bits, with silence after them
static std::vector<cplx> signalOf(DqpskModulator &mod,
                                  const std::vector<uint8_t> &bits)
{
    const size_t symbols = bits.size() / 2;
    std::vector<int16_t> i(mod.samples(symbols + TAIL));
    std::vector<int16_t> q(i.size());
    size_t n = mod.modulate(bits.data(), symbols, i.data(), q.data());
    n += mod.modulate(nullptr, TAIL, &i[n], &q[n]);
    REQUIRE(n == i.size());

    std::vector<cplx> out(n);
    for (size_t k = 0; k < n; k++)
        out[k] = cplx(i[k], q[k]);

    return out;
}

// A receiver's matched filter at the middle of a symbol
static cplx matched(const std::vector<cplx> &signal, const size_t symbol,
                    const int perSymbol)
{
    const long centre = static_cast<long>(symbol + DqpskModulator::DELAY)
                      * perSymbol;
    cplx sum(0.0, 0.0);
    for (int k = -FILTER_SYMBOLS * perSymbol; k <= FILTER_SYMBOLS * perSymbol;
         k++) {
        const long n = centre + k;
        if ((n < 0) || (n >= static_cast<long>(signal.size())))
            continue;

        sum += signal[n] * rootRaisedCosine(static_cast<double>(k) / perSymbol);
    }

    return sum;
}

// Share of the power of a signal at 144 kHz between two frequencies
static double bandPower(const std::vector<cplx> &signal, const double from,
                        const double to)
{
    static constexpr size_t LENGTH = 4096;
    static constexpr double RATE = 144000.0;
    static constexpr double BIN = 250.0;
    double power = 0.0;

    for (double hz = from; hz < to; hz += BIN) {
        cplx sum(0.0, 0.0);
        for (size_t n = 0; n < LENGTH; n++) {
            double window = 0.5 - 0.5 * std::cos(2.0 * PI * n / LENGTH);
            sum += signal[n + 100] * window
                 * std::polar(1.0, -2.0 * PI * hz * n / RATE);
        }
        power += std::norm(sum);
    }

    return power;
}

TEST_CASE("pi/4-DQPSK modulator's symbols come back from a matched filter",
          "[modem][dqpsk]")
{
    const std::vector<uint8_t> bits = randomBits(2 * SYMBOLS, 1);
    DqpskModulator mod;

    for (uint8_t decimation = 1; decimation <= 2; decimation++) {
        mod.init(decimation);
        const std::vector<cplx> signal = signalOf(mod, bits);
        const int perSymbol = DqpskModulator::OVERSAMPLING / decimation;

        size_t errors = 0;
        double squares = 0.0;
        cplx before = matched(signal, 0, perSymbol);
        for (size_t k = 1; k < SYMBOLS; k++) {
            const cplx now = matched(signal, k, perSymbol);
            const double want = STEP[(bits[2 * k] << 1) | bits[2 * k + 1]];
            const double error =
                std::arg(now * std::conj(before) * std::polar(1.0, -want));
            errors += (std::fabs(error) > PI / 4) ? 1 : 0;
            squares += error * error;
            before = now;
        }

        REQUIRE(errors == 0);
        REQUIRE(std::sqrt(squares / SYMBOLS) < 0.02);
    }
}

TEST_CASE("pi/4-DQPSK modulator keeps to its channel", "[modem][dqpsk]")
{
    DqpskModulator mod;
    mod.init(1);
    const std::vector<cplx> signal = signalOf(mod, randomBits(2 * SYMBOLS, 2));

    // The next channel is 25 kHz away and as wide as this one, 18 kHz
    const double own = bandPower(signal, -9000.0, 9000.0);
    const double above = bandPower(signal, 16000.0, 34000.0);
    const double below = bandPower(signal, -34000.0, -16000.0);
    REQUIRE(10.0 * std::log10(above / own) < -50.0);
    REQUIRE(10.0 * std::log10(below / own) < -50.0);
}

TEST_CASE("pi/4-DQPSK modulator gives the frequency of its own signal",
          "[modem][dqpsk]")
{
    static constexpr int16_t ENOUGH = 3000; // amplitude with a sure angle
    const std::vector<uint8_t> bits = randomBits(2 * SYMBOLS, 3);
    DqpskModulator mod;

    for (uint8_t decimation = 1; decimation <= 3; decimation++) {
        const double rate = 144000.0 / decimation;
        mod.init(decimation);
        std::vector<int16_t> hz(mod.samples(SYMBOLS));
        std::vector<int16_t> amplitude(hz.size());
        std::vector<int16_t> i(hz.size());
        std::vector<int16_t> q(hz.size());

        mod.init(decimation);
        REQUIRE(
            mod.modulateFm(bits.data(), SYMBOLS, hz.data(), amplitude.data())
            == hz.size());
        mod.init(decimation);
        REQUIRE(mod.modulate(bits.data(), SYMBOLS, i.data(), q.data())
                == hz.size());

        // A frequency modulator: the phase is the sum of the frequencies
        double phase = 0.0;
        double worst = 0.0;
        for (size_t n = 0; n < hz.size(); n++) {
            phase += 2.0 * PI * hz[n] / rate;
            const double size = std::abs(cplx(i[n], q[n]));
            REQUIRE(std::fabs(amplitude[n] - size) < 2.0);
            if ((n < 100) || (amplitude[n] < ENOUGH))
                continue;

            // A turn too fast for one sample is finished in the next
            if ((std::abs(hz[n]) == INT16_MAX)
                || (std::abs(hz[n - 1]) == INT16_MAX))
                continue;

            const cplx turned = cplx(i[n], q[n]) * std::polar(1.0, -phase);
            worst = std::max(worst, std::fabs(std::arg(turned)));
        }
        REQUIRE(worst < 0.02);
    }
}

TEST_CASE("pi/4-DQPSK modulator shapes the rise and fall of a burst",
          "[modem][dqpsk]")
{
    static constexpr size_t BURST = 235;
    static constexpr size_t GAP = 21;
    const std::vector<uint8_t> bits = randomBits(2 * BURST, 4);
    DqpskModulator mod;
    mod.init(3);

    std::vector<int16_t> hz(mod.samples(GAP) + mod.samples(BURST)
                            + mod.samples(GAP) + 3);
    std::vector<int16_t> amplitude(hz.size());
    size_t n = mod.modulateFm(nullptr, GAP, hz.data(), amplitude.data());
    const size_t start = n;
    n += mod.modulateFm(bits.data(), BURST, &hz[n], &amplitude[n]);
    const size_t end = n;
    n += mod.modulateFm(nullptr, GAP, &hz[n], &amplitude[n]);
    REQUIRE(n <= hz.size());
    REQUIRE(n + 6 > hz.size());

    // Nothing before the pulse of the first symbol, nor after the last one's
    const size_t delay = mod.samples(3 * DqpskModulator::DELAY) / 3;
    for (size_t k = 0; k + delay + 12 < start + delay; k++)
        REQUIRE(amplitude[k] < 200);
    REQUIRE(amplitude[start + delay + 3] > DqpskModulator::AMPLITUDE / 8);
    REQUIRE(amplitude[end + delay - 3] > DqpskModulator::AMPLITUDE / 8);
    for (size_t k = end + 2 * delay + 2; k < n; k++)
        REQUIRE(amplitude[k] < 200);

    // No step: the amplitude never jumps by half its top between samples
    for (size_t k = 1; k < n; k++)
        REQUIRE(std::abs(amplitude[k] - amplitude[k - 1])
                < DqpskModulator::AMPLITUDE);
}
