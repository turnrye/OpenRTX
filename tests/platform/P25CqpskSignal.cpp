/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <array>
#include <cmath>
#include <random>

#include "core/fir.hpp"
#include "protocols/P25/modem/Nid.hpp"
#include "P25CqpskSignal.hpp"

using namespace P25CqpskSignal;

static constexpr size_t SAMPLES_PER_SYMBOL = IQ_RATE / P25::SYMBOL_RATE;

/*
 * Nyquist raised cosine of TIA-102.BAAA-A 9.3 (page 41): flat to 1920 Hz,
 * zero from 2880 Hz, so the roll-off is 0.2 at 4800 symbols/s. The impulse
 * response is truncated to RC_SPAN symbols either side of its peak.
 */
static constexpr float RC_ROLLOFF = 0.2f;
static constexpr size_t RC_SPAN = 16;

/*
 * Symbols written after the last unit: they push the last symbols through
 * the modulator filter and the receiver's 45-tap integrate and dump.
 */
static constexpr size_t TAIL_SYMBOLS = 64;

/*
 * Audio low pass of a radio's receive path: a windowed sinc at 24 kHz with
 * unity gain at DC, so it keeps the area of discriminator clicks.
 */
static constexpr float AUDIO_CUTOFF = 3500.0f;
static constexpr size_t AUDIO_TAPS = 31;

static float raisedCosine(const float t)
{
    if (std::fabs(t) < 1e-6f)
        return 1.0f;

    const float x = 2.0f * RC_ROLLOFF * t;
    if (std::fabs(std::fabs(x) - 1.0f) < 1e-6f)
        return (M_PI / 4.0f) * std::sin(M_PI * t) / (M_PI * t);

    return (std::sin(M_PI * t) / (M_PI * t))
         * (std::cos(M_PI * RC_ROLLOFF * t) / (1.0f - x * x));
}

static int8_t symbolOfDibit(const uint8_t dibit)
{
    // TIA-102.BAAA-A Table 9-1 (page 41)
    static constexpr std::array<int8_t, 4> SYMBOLS = { +1, +3, -1, -3 };
    return SYMBOLS[dibit & 0x03];
}

static float wrap(const float phase)
{
    return phase - (2.0f * M_PI) * std::round(phase / (2.0f * M_PI));
}

static const std::array<float, AUDIO_TAPS> &audioTaps()
{
    static std::array<float, AUDIO_TAPS> taps;
    static bool ready = false;

    if (ready)
        return taps;

    const float fc = AUDIO_CUTOFF / RX_RATE;
    const float centre = (AUDIO_TAPS - 1) / 2.0f;
    float sum = 0.0f;
    for (size_t i = 0; i < AUDIO_TAPS; i++) {
        const float n = i - centre;
        float h = 2.0f * fc;
        if (n != 0.0f)
            h = std::sin(2.0f * M_PI * fc * n) / (M_PI * n);
        const float w = 0.54f
                      - 0.46f * std::cos(2.0f * M_PI * i / (AUDIO_TAPS - 1));
        taps[i] = h * w;
        sum += taps[i];
    }

    for (float &tap : taps)
        tap /= sum;

    ready = true;
    return taps;
}

std::vector<P25::frame_t> P25CqpskSignal::lduFrames(const size_t count,
                                                    const uint32_t seed,
                                                    const uint16_t nac)
{
    std::vector<P25::frame_t> frames;
    uint32_t rng = seed;

    for (size_t index = 0; index < count; index++) {
        P25::frame_t f;
        std::copy(P25::FS_SYNC_BYTES.begin(), P25::FS_SYNC_BYTES.end(),
                  f.begin());

        // Deterministic content: LCG bytes, unique for every unit.
        rng = 0x41C64E6D * (rng ^ index) + 0x3039;
        for (size_t i = P25::FS_SYNC_BYTES.size(); i < f.size(); i++) {
            rng = 0x41C64E6D * rng + 0x3039;
            f[i] = static_cast<uint8_t>(rng >> 16);
        }

        uint8_t nid[P25::Nid::BYTES];
        const uint8_t duid = ((index & 1) != 0) ? P25::Nid::DUID_LDU2 :
                                                  P25::Nid::DUID_LDU1;
        P25::Nid::encode(nac, duid, nid);
        P25::Nid::toFrame(nid, f.data());
        frames.push_back(f);
    }

    return frames;
}

std::vector<int8_t>
P25CqpskSignal::symbols(const std::vector<P25::frame_t> &frames,
                        const size_t preamble)
{
    std::vector<int8_t> out;
    std::mt19937 rng(preamble);

    for (size_t i = 0; i < preamble; i++)
        out.push_back(symbolOfDibit(rng()));

    for (const auto &frame : frames) {
        for (uint8_t byte : frame) {
            for (int shift = 6; shift >= 0; shift -= 2)
                out.push_back(symbolOfDibit(byte >> shift));
        }
    }

    for (size_t i = 0; i < TAIL_SYMBOLS; i++)
        out.push_back(symbolOfDibit(rng()));

    return out;
}

size_t P25CqpskSignal::firstCentre()
{
    return RC_SPAN * SAMPLES_PER_SYMBOL;
}

std::vector<std::complex<float>>
P25CqpskSignal::modulate(const std::vector<int8_t> &symbols,
                         const float clockPpm)
{
    const double period = SAMPLES_PER_SYMBOL * (1.0 + 1.0e-6 * clockPpm);
    const size_t length = static_cast<size_t>(
        std::ceil(symbols.size() * period + 2 * firstCentre()));
    std::vector<std::complex<float>> iq(length);

    float phase = 0.0f;
    for (size_t k = 0; k < symbols.size(); k++) {
        // Table 9-1: the symbol steps the carrier phase by symbol * 45 deg.
        phase = wrap(phase + symbols[k] * static_cast<float>(M_PI / 4.0));
        const std::complex<float> impulse = std::polar(1.0f, phase);

        const double centre = firstCentre() + k * period;
        const double span = RC_SPAN * SAMPLES_PER_SYMBOL;
        const size_t first = static_cast<size_t>(std::ceil(centre - span));
        const size_t last = std::min<size_t>(centre + span, length - 1);
        for (size_t n = first; n <= last; n++) {
            const float t = (n - centre) / SAMPLES_PER_SYMBOL;
            iq[n] += impulse * raisedCosine(t);
        }
    }

    return iq;
}

std::vector<std::complex<float>>
P25CqpskSignal::transmit(const std::vector<std::complex<float>> &iq,
                         const Channel &channel)
{
    std::vector<std::complex<float>> out(iq.size());
    std::mt19937 rng(channel.seed);
    const float delay = channel.echoDelay * IQ_RATE;
    const size_t whole = static_cast<size_t>(delay);
    const float frac = delay - whole;
    const float sigma = channel.noiseRms / std::sqrt(2.0f);

    auto gaussian = [&rng]() {
        const double u1 = (rng() + 1.0) / 4294967296.0;
        const double u2 = rng() / 4294967296.0;
        return static_cast<float>(std::sqrt(-2.0 * std::log(u1))
                                  * std::cos(2.0 * M_PI * u2));
    };

    for (size_t n = 0; n < iq.size(); n++) {
        const double t = static_cast<double>(n) / IQ_RATE;
        std::complex<float> y = iq[n];

        if ((channel.echoGain > 0.0f) && (n >= (whole + 1))) {
            // Linear interpolation: the signal is far below Nyquist.
            const std::complex<float> late = (1.0f - frac) * iq[n - whole]
                                           + frac * iq[n - whole - 1];
            const float rot = 2.0 * M_PI * channel.echoOffset * t;
            y += channel.echoGain * late * std::polar(1.0f, rot);
        }

        y *= std::polar(
            1.0f, static_cast<float>(std::fmod(
                      2.0 * M_PI * channel.carrierOffset * t, 2.0 * M_PI)));

        if (sigma > 0.0f)
            y += std::complex<float>(sigma * gaussian(), sigma * gaussian());

        out[n] = y;
    }

    return out;
}

std::vector<int16_t>
P25CqpskSignal::discriminate(const std::vector<std::complex<float>> &iq,
                             const Receiver &receiver)
{
    static constexpr size_t DECIMATION = IQ_RATE / RX_RATE;
    std::vector<int16_t> out;
    Fir<float, AUDIO_TAPS> audio(audioTaps());

    /*
     * The receiver works at RX_RATE: the signal sits far below its Nyquist
     * frequency, so every other IQ sample is kept as is. Output sample m is
     * the phase step from IQ sample m to m + 1, so the sum over a symbol
     * equals the phase change between its edges, wraps aside.
     */
    for (size_t n = 0; (n + DECIMATION) < iq.size(); n += DECIMATION) {
        const float step = std::arg(iq[n + DECIMATION] * std::conj(iq[n]));
        float hz = step * RX_RATE / (2.0f * M_PI);

        if (receiver.audioLowPass)
            hz = audio(hz);

        if (receiver.clip > 0.0f)
            hz = std::max(-receiver.clip, std::min(receiver.clip, hz));

        const float value = std::round(hz * receiver.scale);
        out.push_back(static_cast<int16_t>(
            std::max(-32768.0f, std::min(32767.0f, value))));
    }

    return out;
}

std::vector<int8_t>
P25CqpskSignal::differentialDetect(const std::vector<std::complex<float>> &iq,
                                   const size_t count)
{
    std::vector<int8_t> out;
    std::complex<float> previous(1.0f, 0.0f);

    for (size_t k = 0; k < count; k++) {
        const std::complex<float> current =
            iq[firstCentre() + k * SAMPLES_PER_SYMBOL];
        const float step = std::arg(current * std::conj(previous));
        long symbol = std::lround(step / (M_PI / 4.0));
        out.push_back(static_cast<int8_t>(symbol));
        previous = current;
    }

    return out;
}
