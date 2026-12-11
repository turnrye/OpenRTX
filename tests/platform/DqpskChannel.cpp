/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <algorithm>
#include <cmath>

#include "DqpskChannel.hpp"

using cplx = std::complex<double>;

static constexpr double PI = 3.14159265358979323846;
static constexpr double ROLL_OFF = 0.35;

static constexpr size_t IF_GRID = 2048;
static constexpr int INT16_BITS = 16;

/**
 * Group delay of the AK2365A's IF filter at its widest setting, read off
 * the plot "BPF F0" on page 17 of the datasheet, AKM AK2365A MS1591-E-03,
 * https://datasheet.chipsmall.com/AK2365A/123777.pdf. Beyond the plot the
 * delay is taken to fall back to that of the centre at +-15 kHz.
 */
static constexpr struct dqpskDelayPoint AK2365A_DELAY[] = {
    { -15000.0, 87e-6 }, { -9300.0, 150e-6 }, { -7900.0, 190e-6 },
    { -6600.0, 150e-6 }, { -4700.0, 100e-6 }, { -2000.0, 89e-6 },
    { 0.0, 87e-6 },      { 2000.0, 89e-6 },   { 4300.0, 95e-6 },
    { 5500.0, 125e-6 },  { 6800.0, 170e-6 },  { 8000.0, 200e-6 },
    { 9000.0, 165e-6 },  { 10600.0, 100e-6 }, { 15000.0, 87e-6 },
};

const struct dqpskFrontEnd DqpskChannel::FRONT_AK2365A = {
    AK2365A_DELAY,                                    // groupDelay
    sizeof(AK2365A_DELAY) / sizeof(AK2365A_DELAY[0]), // delayPoints
    7526.0,                                           // ifHalfWidth
    { 100000.0, 22000.0 },                            // rcPoles
    0.0,                                              // afCorner
    20000.0,                                          // fullScaleHz
    8,                                                // ifOrder
    0,                                                // afOrder
    12,                                               // adcBits
};

/*
 * A MODEL of the C62, not a measurement: the BK4819 publishes no filter
 * response. The receive path is the 25 kHz mode with both RF filters at
 * their widest, as radio_C62.cpp sets it for TETRA.
 *  - IF filter: 4.5 kHz in the BK4819 V3 register list (REG_43 <14:12> = 7),
 *    doubled in 25 kHz mode, as Wojciech Kaczmarski SP5WWP reads it in the
 *    README of his C62 TETRA receiver, branch c62/tetra of
 *    https://github.com/sp5wwp/OpenRTX, commit 0fbbe83, scripts/c62/README.md
 *    section 4. The list does not say at what level: +-9 kHz is taken as
 *    the 6 dB point of a Butterworth filter of order 6, the order of the
 *    channel filter of his model, scripts/c62_tetra_sim.py, with the group
 *    delay of that Butterworth filter.
 *  - After the detector: the 4th order low-pass at 20 kHz of the same
 *    model, standing for the AF DAC of the BK4819 and the codec's ADC.
 *  - The codec's 16 bit ADC at full scale for 14270 Hz: 0.4355 Hz per LSB,
 *    from the gain of the direct mode demodulator of the same branch,
 *    CONFIG_TETRA_BURST_GAIN = 1.9e-5 rad per LSB summed over the 8
 *    samples of a symbol at 144 kHz (platform/targets/c62/hwconfig.h there),
 *    with the BK4819 RX gains and the codec RX gains this tree also uses.
 */
const struct dqpskFrontEnd DqpskChannel::FRONT_BK4819 = {
    nullptr,      // groupDelay
    0,            // delayPoints
    9000.0,       // ifHalfWidth
    { 0.0, 0.0 }, // rcPoles
    20000.0,      // afCorner
    14270.0,      // fullScaleHz
    6,            // ifOrder
    4,            // afOrder
    16,           // adcBits
};

/* Phase step of a symbol, in units of pi/4, by its two bits */
static constexpr int8_t PHASE_STEP[4] = { 1, 3, -1, -3 };

constexpr uint32_t DqpskChannel::SYMBOL_RATE;
constexpr uint32_t DqpskChannel::OUTPUT_RATE;
constexpr uint32_t DqpskChannel::MODEL_RATE;
constexpr size_t DqpskChannel::SYMBOL_SAMPLES;
constexpr size_t DqpskChannel::ADC_STEP;
constexpr size_t DqpskChannel::PULSE_SPAN;
constexpr size_t DqpskChannel::IF_BEFORE;
constexpr size_t DqpskChannel::IF_TAPS;
constexpr int8_t DqpskChannel::NO_CARRIER;

/**
 * Group delay of a Butterworth low-pass filter, the IF filter seen from its
 * centre, at a frequency: the sum of what each of its poles adds.
 */
static double butterworthDelay(const struct dqpskFrontEnd &front,
                               const double hz)
{
    const int order = front.ifOrder;
    const double corner = 2.0 * PI * front.ifHalfWidth
                        / std::pow(3.0, 0.5 / order);
    const double w = 2.0 * PI * hz;
    double delay = 0.0;

    for (int k = 0; k < order; k++) {
        const double angle = PI * (2 * k + order + 1) / (2.0 * order);
        const double sigma = -corner * std::cos(angle);
        const double centre = corner * std::sin(angle);
        delay += sigma / (sigma * sigma + (w - centre) * (w - centre));
    }

    return delay;
}

/**
 * Group delay of the IF filter at a frequency, between the points of its
 * table.
 */
static double groupDelay(const struct dqpskFrontEnd &front, const double hz)
{
    const struct dqpskDelayPoint *delay = front.groupDelay;
    const size_t points = front.delayPoints;

    if (delay == nullptr)
        return butterworthDelay(front, hz);

    if (hz <= delay[0].hz)
        return delay[0].s;

    for (size_t i = 1; i < points; i++) {
        const struct dqpskDelayPoint &a = delay[i - 1];
        const struct dqpskDelayPoint &b = delay[i];
        if (hz <= b.hz)
            return a.s + (b.s - a.s) * (hz - a.hz) / (b.hz - a.hz);
    }

    return delay[points - 1].s;
}

/**
 * Gain of the IF filter at an offset from its centre.
 */
static double ifGain(const struct dqpskFrontEnd &front, const double hz)
{
    const int order = front.ifOrder;
    const double corner = front.ifHalfWidth / std::pow(3.0, 0.5 / order);

    return 1.0 / std::sqrt(1.0 + std::pow(hz / corner, 2 * order));
}

/**
 * Root raised cosine pulse at a time in symbols.
 */
static double rootRaisedCosine(const double t)
{
    const double a = ROLL_OFF;

    if (std::fabs(t) < 1e-9)
        return 1.0 - a + 4.0 * a / PI;

    if (std::fabs(std::fabs(t) - 1.0 / (4.0 * a)) < 1e-9) {
        return (a / std::sqrt(2.0))
             * ((1.0 + 2.0 / PI) * std::sin(PI / (4.0 * a))
                + (1.0 - 2.0 / PI) * std::cos(PI / (4.0 * a)));
    }

    double num = std::sin(PI * t * (1.0 - a))
               + 4.0 * a * t * std::cos(PI * t * (1.0 + a));
    double den = PI * t * (1.0 - 16.0 * a * a * t * t);
    return num / den;
}

/**
 * One pole low-pass, the bilinear transform of an RC.
 */
struct onePole {
    double b;     ///< Gain of the input and of the one before.
    double a;     ///< Gain of the output before.
    double input; ///< Input before.
    double out;   ///< Output before.
};

static struct onePole makePole(const double hz, const double rate)
{
    double k = std::tan(PI * hz / rate);
    struct onePole pole;
    pole.b = k / (1.0 + k);
    pole.a = (1.0 - k) / (1.0 + k);
    pole.input = 0.0;
    pole.out = 0.0;

    return pole;
}

static double runPole(struct onePole &pole, const double input)
{
    pole.out = pole.b * (input + pole.input) + pole.a * pole.out;
    pole.input = input;
    return pole.out;
}

/**
 * Second order low-pass section, the bilinear transform of an analog one:
 * the low-pass of the "Audio EQ Cookbook" by Robert Bristow-Johnson.
 */
struct biquad {
    double b0;     ///< Gain of the input.
    double b1;     ///< Gain of the input before.
    double b2;     ///< Gain of the input two before.
    double a1;     ///< Gain of the output before, negated.
    double a2;     ///< Gain of the output two before, negated.
    double in[2];  ///< Inputs before.
    double out[2]; ///< Outputs before.
};

/**
 * The sections of a Butterworth low-pass filter of even order.
 */
static std::vector<struct biquad>
makeButterworth(const double hz, const uint8_t order, const double rate)
{
    std::vector<struct biquad> sections;
    const double w = 2.0 * PI * hz / rate;

    for (uint8_t k = 0; k < (order / 2); k++) {
        const double q = 1.0 / (2.0 * std::cos(PI * (2 * k + 1) / (2 * order)));
        const double alpha = std::sin(w) / (2.0 * q);
        const double a0 = 1.0 + alpha;
        struct biquad section = {};
        section.b0 = (1.0 - std::cos(w)) / (2.0 * a0);
        section.b1 = (1.0 - std::cos(w)) / a0;
        section.b2 = section.b0;
        section.a1 = -2.0 * std::cos(w) / a0;
        section.a2 = (1.0 - alpha) / a0;
        sections.push_back(section);
    }

    return sections;
}

/**
 * Run a second order section on a sample.
 */
static double runBiquad(struct biquad &s, const double input)
{
    const double output = s.b0 * input + s.b1 * s.in[0] + s.b2 * s.in[1]
                        - s.a1 * s.out[0] - s.a2 * s.out[1];
    s.in[1] = s.in[0];
    s.in[0] = input;
    s.out[1] = s.out[0];
    s.out[0] = output;
    return output;
}

DqpskChannel::DqpskChannel(const struct dqpskChannelSetup &setup) :
    setup(setup), rng(setup.seed), spare(0.0), haveSpare(false)
{
    makeFilters();
}

DqpskChannel::~DqpskChannel()
{
}

struct dqpskChannelSetup
DqpskChannel::clean(const struct dqpskFrontEnd &frontEnd)
{
    struct dqpskChannelSetup setup;
    setup.frontEnd = &frontEnd;
    setup.carrierHz = 0.0;
    setup.esN0 = 0.0;
    setup.biasHz = 0.0;
    setup.fullScaleHz = frontEnd.fullScaleHz;
    setup.seed = 1;
    setup.noise = false;

    return setup;
}

void DqpskChannel::idle(const size_t count)
{
    symbols.insert(symbols.end(), count, NO_CARRIER);
}

void DqpskChannel::transmit(const std::vector<uint8_t> &bits)
{
    for (size_t i = 0; (i + 1) < bits.size(); i += 2)
        symbols.push_back(static_cast<int8_t>((bits[i] << 1) | bits[i + 1]));
}

void DqpskChannel::inject(const int16_t *inPhase, const int16_t *quadrature,
                          const size_t count, const int16_t amplitude,
                          const uint32_t rate)
{
    Injection in;
    in.at = symbols.size() * SYMBOL_SAMPLES;
    in.step = MODEL_RATE / rate;
    in.values.reserve(count);
    for (size_t i = 0; i < count; i++)
        in.values.push_back(cplx(inPhase[i], quadrature[i]) * pulseTop
                            / static_cast<double>(amplitude));

    const size_t length = count * in.step;
    idle((length + SYMBOL_SAMPLES - 1) / SYMBOL_SAMPLES);
    injections.push_back(std::move(in));
}

std::vector<int16_t> DqpskChannel::samples()
{
    const size_t lead = PULSE_SPAN * SYMBOL_SAMPLES + IF_BEFORE;
    const size_t length = symbols.size() * SYMBOL_SAMPLES;
    std::vector<cplx> signal(length + pulse.size() + IF_TAPS, cplx(0.0, 0.0));

    /* The transmitter: each symbol turns the carrier and sends a pulse */
    int phase = 0;
    for (size_t k = 0; k < symbols.size(); k++) {
        if (symbols[k] == NO_CARRIER)
            continue;
        phase = (phase + PHASE_STEP[symbols[k]] + 8) % 8;
        cplx value = std::polar(1.0, phase * PI / 4.0);
        cplx *at = &signal[k * SYMBOL_SAMPLES];
        for (size_t i = 0; i < pulse.size(); i++)
            at[i] += value * pulse[i];
    }

    /*
     * The signals made elsewhere, brought to the model's rate by linear
     * interpolation (the IF filter removes its images) and through the IF
     * filter, at the place their symbols would have had.
     */
    for (const auto &in : injections) {
        const size_t start = in.at + PULSE_SPAN * SYMBOL_SAMPLES;
        for (size_t m = 0; m < in.values.size() * in.step; m++) {
            const size_t i = m / in.step;
            const double f = static_cast<double>(m % in.step) / in.step;
            const cplx next = ((i + 1) < in.values.size()) ? in.values[i + 1] :
                                                             cplx(0.0, 0.0);
            const cplx value = in.values[i] * (1.0 - f) + next * f;
            if (std::norm(value) == 0.0)
                continue;

            cplx *at = &signal[start + m];
            for (size_t j = 0; j < IF_TAPS; j++)
                at[j] += value * ifFilter[j];
        }
    }

    /*
     * White noise through the IF filter. One value in ADC_STEP is not
     * zero: that is white as well, and the filter is far narrower than
     * the rate of those values.
     */
    if (setup.noise) {
        double density = 1.0 / (SYMBOL_RATE * std::pow(10.0, setup.esN0 / 10));
        double sigma = std::sqrt(density * MODEL_RATE * ADC_STEP / 2.0);
        size_t shift = lead - IF_BEFORE;
        for (size_t n = 0; n < length; n += ADC_STEP) {
            double re = gaussian();
            double im = gaussian();
            cplx value = sigma * cplx(re, im);
            cplx *at = &signal[n + shift];
            for (size_t i = 0; i < IF_TAPS; i++)
                at[i] += value * ifFilter[i];
        }
    }

    /* Limiter, discriminator, the filters after it and the ADC */
    const struct dqpskFrontEnd &front = *setup.frontEnd;
    std::vector<struct onePole> poles;
    for (const double pole : front.rcPoles) {
        if (pole > 0.0)
            poles.push_back(makePole(pole, MODEL_RATE));
    }

    std::vector<struct biquad> af;
    if (front.afCorner > 0.0)
        af = makeButterworth(front.afCorner, front.afOrder, MODEL_RATE);

    const double halfRange = std::ldexp(1.0, front.adcBits - 1);
    const double toInt16 = std::ldexp(1.0, INT16_BITS - front.adcBits);
    std::vector<int16_t> out;
    out.reserve(length / ADC_STEP);
    for (size_t n = 0; n < length; n++) {
        cplx turn = signal[n + lead] * std::conj(signal[n + lead - 1]);
        double hz = 0.0;
        if (std::norm(turn) > 0.0)
            hz = std::arg(turn) * MODEL_RATE / (2.0 * PI) + setup.carrierHz;
        for (auto &pole : poles)
            hz = runPole(pole, hz);
        for (auto &section : af)
            hz = runBiquad(section, hz);
        if ((n % ADC_STEP) != 0)
            continue;

        double code =
            std::round((hz + setup.biasHz) / setup.fullScaleHz * halfRange);
        code = std::max(-halfRange, std::min(halfRange - 1, code));
        out.push_back(static_cast<int16_t>(code * toInt16));
    }

    return out;
}

void DqpskChannel::makeFilters()
{
    /*
     * Response of the IF filter on a grid. Its phase is minus the integral
     * of the group delay from the centre.
     */
    const struct dqpskFrontEnd &front = *setup.frontEnd;
    const double step = static_cast<double>(MODEL_RATE) / IF_GRID;
    std::vector<cplx> response(IF_GRID);
    double phase = 0.0;
    for (size_t k = 0; k <= IF_GRID / 2; k++) {
        double hz = k * step;
        response[k] = std::polar(ifGain(front, hz), phase);
        phase -= PI * step
               * (groupDelay(front, hz) + groupDelay(front, hz + step));
    }
    phase = 0.0;
    for (size_t k = 1; k < IF_GRID / 2; k++) {
        double hz = -(k * step);
        phase += PI * step
               * (groupDelay(front, hz) + groupDelay(front, hz + step));
        response[IF_GRID - k] = std::polar(ifGain(front, hz), phase);
    }

    /*
     * Its impulse response, moved down by the carrier offset: filtering a
     * signal that is off centre is filtering the centred one with that.
     */
    const double offset = 2.0 * PI * setup.carrierHz / MODEL_RATE;
    ifFilter.assign(IF_TAPS, cplx(0.0, 0.0));
    for (size_t i = 0; i < IF_TAPS; i++) {
        double n = static_cast<double>(i) - IF_BEFORE;
        cplx sum(0.0, 0.0);
        for (size_t k = 0; k < IF_GRID; k++) {
            double bin = static_cast<double>(k);
            if (k >= IF_GRID / 2)
                bin -= IF_GRID;
            sum += response[k] * std::polar(1.0, 2.0 * PI * bin * n / IF_GRID);
        }
        ifFilter[i] = sum / static_cast<double>(IF_GRID)
                    * std::polar(1.0, -offset * n);
    }

    /* The transmitter's pulse, for a signal of unit power, after the IF */
    const size_t taps = 2 * PULSE_SPAN * SYMBOL_SAMPLES + 1;
    std::vector<double> shape(taps);
    double energy = 0.0;
    for (size_t i = 0; i < taps; i++) {
        double t = (static_cast<double>(i) - PULSE_SPAN * SYMBOL_SAMPLES)
                 / SYMBOL_SAMPLES;
        shape[i] = rootRaisedCosine(t);
        energy += shape[i] * shape[i];
    }
    double scale = std::sqrt(SYMBOL_SAMPLES / energy);
    pulseTop = scale * shape[PULSE_SPAN * SYMBOL_SAMPLES];

    pulse.assign(taps + IF_TAPS - 1, cplx(0.0, 0.0));
    for (size_t i = 0; i < taps; i++) {
        for (size_t j = 0; j < IF_TAPS; j++)
            pulse[i + j] += scale * shape[i] * ifFilter[j];
    }
}

double DqpskChannel::gaussian()
{
    if (haveSpare) {
        haveSpare = false;
        return spare;
    }

    /* Box-Muller, the same with every standard library */
    double u = (rng() + 1.0) / 4294967297.0;
    double v = rng() / 4294967296.0;
    double radius = std::sqrt(-2.0 * std::log(u));
    spare = radius * std::sin(2.0 * PI * v);
    haveSpare = true;
    return radius * std::cos(2.0 * PI * v);
}
