/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_CLOCK_RECOVERY_H
#define MODEM_CLOCK_RECOVERY_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>

namespace Modem
{

/**
 * Symbol clock recovery from the zero crossings: the sampling point is the
 * phase, within a symbol, before the energy of the crossings changes sign.
 * The estimate is meaningful only when synchronised with the stream.
 */
class ClockRecovery
{
public:
    /**
     * Most samples per symbol the clock recovery handles.
     */
    static constexpr size_t MAX_SPS = 10;

    /**
     * Constructor.
     */
    ClockRecovery();

    /**
     * Destructor.
     */
    ~ClockRecovery();

    /**
     * Set the samples per symbol and reset the state.
     *
     * @param samplesPerSymbol: samples per symbol, at most MAX_SPS.
     */
    void init(const size_t samplesPerSymbol);

    /**
     * Reset the internal state.
     */
    void reset();

    /**
     * Process a new sample.
     *
     * @param sample: baseband sample.
     * @param phase: phase of the sample within a symbol, 0 for the first
     * sample after a reset.
     */
    void sample(const int16_t sample, const size_t phase)
    {
        int32_t delta = static_cast<int32_t>(sample)
                      - static_cast<int32_t>(prevSample);

        if ((sample + prevSample) < 0)
            delta = -delta;

        energy[phase] += delta;
        prevSample = sample;
        measured = true;
    }

    /**
     * Update the best sampling point estimate and start a new
     * measurement.
     */
    void update();

    /**
     * Get the best sampling point estimate, in the range
     * [0, samplesPerSymbol - 1].
     *
     * @return sampling point.
     */
    uint8_t samplingPoint() const
    {
        return sp;
    }

private:
    std::array<int32_t, MAX_SPS> energy; ///< Crossing energy per phase
    size_t sps;                          ///< Samples per symbol
    int16_t prevSample;                  ///< Previous sample
    uint8_t sp;                          ///< Sampling point estimate
    bool measured;                       ///< Samples measured since update
};

} // namespace Modem

#endif // MODEM_CLOCK_RECOVERY_H
