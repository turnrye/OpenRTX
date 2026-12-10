/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DQPSKCHANNEL_H
#define DQPSKCHANNEL_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <complex>
#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

/**
 * What the channel and the receiver do to the signal.
 */
struct dqpskChannelSetup {
    double carrierHz;   ///< Carrier offset of the transmitter.
    double esN0;        ///< Symbol energy over noise density, dB.
    double biasHz;      ///< What the discriminator reads on a centred carrier.
    double fullScaleHz; ///< Deviation at the full scale of the ADC.
    uint32_t seed;      ///< Noise generator seed.
    bool noise;         ///< False: no noise at all, esN0 is not used.
};

/**
 * Receiver input for tests of pi/4-DQPSK at 18000 symbols per second: the
 * symbols of a transmitter, root raised cosine of roll-off 0.35, through a
 * model of the receive path of the CS7000-PLUS, as the baseband samples its
 * firmware reads at 48 kHz.
 *
 * The model works at 432 kHz and is the one the calibration in
 * platform/drivers/baseband/dqpsk_cal_AK2365A.c was made with:
 *  - noise, white, at a given Es/N0
 *  - the IF filter of the AK2365A at its widest setting: the magnitude of
 *    a Butterworth filter of order 8 that is 6 dB down at +-7526 Hz, which
 *    fits a sweep of a radio, with the group delay of the datasheet
 *  - an ideal limiter and FM discriminator
 *  - the two RC poles between the detector and the ADC, at 100 and 22 kHz
 *  - the 12 bit ADC taking every ninth sample, without any other filter.
 */
class DqpskChannel
{
public:
    /**
     * Constructor.
     *
     * @param setup: the channel and the receiver.
     */
    explicit DqpskChannel(const struct dqpskChannelSetup &setup);

    /**
     * Destructor.
     */
    ~DqpskChannel();

    /**
     * Setup of a centred transmitter and a receiver as the calibration
     * takes it to be, without noise.
     *
     * @return the setup.
     */
    static struct dqpskChannelSetup clean();

    /**
     * Append a time without a carrier.
     *
     * @param count: duration, in symbols.
     */
    void idle(const size_t count);

    /**
     * Append a transmission. The carrier is there for its symbols only.
     *
     * @param bits: one bit per element, two per symbol, first one first.
     */
    void transmit(const std::vector<uint8_t> &bits);

    /**
     * Get the baseband of everything appended so far.
     *
     * @return samples at 48 kHz, eight for three symbols.
     */
    /**
     * Put a signal made elsewhere on the channel after what was added so
     * far, in place of symbols.
     *
     * @param inPhase: in-phase samples, amplitude for a lone symbol.
     * @param quadrature: quadrature samples.
     * @param count: number of samples.
     * @param amplitude: value of the samples at the top of a lone symbol.
     * @param rate: their sample rate, a divisor of the model's.
     */
    void inject(const int16_t *inPhase, const int16_t *quadrature,
                const size_t count, const int16_t amplitude,
                const uint32_t rate);

    std::vector<int16_t> samples();

    static constexpr uint32_t SYMBOL_RATE = 18000; ///< Symbols per second.
    static constexpr uint32_t OUTPUT_RATE = 48000; ///< Of samples().

private:
    /**
     * Compute the IF filter's impulse response, moved down by the carrier
     * offset, and the pulse a symbol makes at the filter's output.
     */
    void makeFilters();

    /**
     * Draw a Gaussian sample with unit rms.
     *
     * @return the sample.
     */
    double gaussian();

    static constexpr uint32_t MODEL_RATE = 432000; ///< Rate of the model.
    static constexpr size_t SYMBOL_SAMPLES = 24;   ///< At the model's rate.
    static constexpr size_t ADC_STEP = 9;          ///< Model samples per ADC.
    static constexpr size_t PULSE_SPAN = 8;        ///< Symbols either side.
    static constexpr size_t IF_BEFORE = 96;        ///< Taps before time 0.
    static constexpr size_t IF_TAPS = 384;         ///< Taps of the IF filter.
    static constexpr int8_t NO_CARRIER = -1;       ///< Symbol without one.

    /**
     * A signal made elsewhere.
     */
    struct Injection {
        size_t at;   ///< Model sample it starts at.
        size_t step; ///< Model samples a sample.
        std::vector<std::complex<double>> values; ///< Its samples.
    };

    struct dqpskChannelSetup setup;             ///< Channel and receiver.
    std::vector<Injection> injections;          ///< Signals made elsewhere.
    double pulseTop;                            ///< Top of a lone symbol.
    std::vector<int8_t> symbols;                ///< Two bits each, or none.
    std::vector<std::complex<double>> ifFilter; ///< IF impulse response.
    std::vector<std::complex<double>> pulse;    ///< A symbol after the IF.
    std::mt19937 rng;                           ///< Noise generator.
    double spare;                               ///< Second Box-Muller value.
    bool haveSpare;                             ///< Spare is valid.
};

#endif /* DQPSKCHANNEL_H */
