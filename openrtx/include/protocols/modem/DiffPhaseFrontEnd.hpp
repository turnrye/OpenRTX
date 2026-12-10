/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_DIFF_PHASE_FRONT_END_H
#define MODEM_DIFF_PHASE_FRONT_END_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>

namespace Modem
{

/**
 * Front end of a differential-phase receiver working on the output of an FM
 * discriminator. A discriminator gives the rate of change of the carrier
 * phase, so its running sum is the phase itself: the front end interpolates
 * the samples by three and integrates them. The phase change over any
 * stretch of the signal is then the difference of two of its output samples.
 *
 * Phases are 32-bit and wrap: one turn is 2^24, so that a difference shifted
 * right by PHASE_SHIFT and cut to 16 bits is an angle with 2 pi = 65536.
 */
class DiffPhaseFrontEnd
{
public:
    /**
     * Constructor.
     */
    DiffPhaseFrontEnd();

    /**
     * Destructor.
     */
    ~DiffPhaseFrontEnd();

    /**
     * Set the discriminator gain and clear the filter history.
     *
     * @param hzPerLsbQ16: frequency deviation one input LSB stands for, in
     * Hz, as a Q16 fixed-point number.
     * @param inputRate: input sample rate in Hz.
     */
    void init(const uint32_t hzPerLsbQ16, const uint32_t inputRate);

    /**
     * Clear the filter history and the phase.
     */
    void reset();

    /**
     * Process a block of discriminator samples.
     *
     * @param in: input samples.
     * @param len: number of input samples.
     * @param phase: output, INTERPOLATION phases per input sample.
     */
    void process(const int16_t *in, const size_t len, int32_t *phase);

    static constexpr size_t INTERPOLATION = 3; ///< Output per input sample.
    static constexpr unsigned PHASE_SHIFT = 8; ///< Phase bits below 2^-16.

private:
    static constexpr size_t PHASE_TAPS = 20; ///< Taps of one filter phase.
    static constexpr size_t CENTRE = 10;     ///< Filter delay, input samples.

    /**
     * Taps of the two fractional phases of the interpolation filter (the
     * third is a pure delay): a 61-tap Kaiser (beta 5) low-pass at one third
     * of the output band, Q15.
     */
    static const std::array<int16_t, PHASE_TAPS> FRACTION_TAPS;

    std::array<int16_t, 2 * PHASE_TAPS> history; ///< Input, kept twice.
    size_t histPos;                              ///< Next place in history.
    int32_t gainQ16;                             ///< Phase per output LSB.
    uint32_t accum;                              ///< Running phase.
};

} /* Modem */

#endif /* MODEM_DIFF_PHASE_FRONT_END_H */
