/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_GARDNER_TED_H
#define MODEM_GARDNER_TED_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

namespace Modem
{

/**
 * Gardner timing error detector for a multilevel baseband sampled at the
 * symbol centres and half way between them (F. M. Gardner, "A BPSK/QPSK
 * Timing-Error Detector for Sampled Receivers", IEEE Trans. Commun. 34(5),
 * 1986). Between two symbols of different levels the half-way sample
 * crosses the zero level when the timing is right; sampling late moves it
 * toward the newer symbol, sampling early toward the older one.
 *
 * The error is normalised by the square of the outer symbol level, so the
 * gain does not depend on the signal amplitude, and clipped to +-1, so a
 * single noise spike moves the timing by at most the gain.
 */
class GardnerTed
{
public:
    /**
     * Constructor.
     *
     * @param gain: timing correction, in samples, for a unit error. It is
     * negative to move the sampling instant against the error.
     */
    GardnerTed(const float gain);

    /**
     * Destructor.
     */
    ~GardnerTed();

    /**
     * Timing error of a symbol: positive when sampling late.
     *
     * @param symbol: sample at the centre of the symbol.
     * @param middle: sample half a symbol earlier.
     * @param previous: sample at the centre of the previous symbol.
     * @param zero: zero level of the baseband.
     * @param outer: outer symbol level, measured from zero.
     * @return the error, from -1 to +1; 0 if the outer level is unknown.
     */
    static float error(const float symbol, const float middle,
                       const float previous, const float zero,
                       const float outer);

    /**
     * Timing correction for a symbol: the error times the gain.
     *
     * @param symbol: sample at the centre of the symbol.
     * @param middle: sample half a symbol earlier.
     * @param previous: sample at the centre of the previous symbol.
     * @param zero: zero level of the baseband.
     * @param outer: outer symbol level, measured from zero.
     * @return the correction to add to the symbol centre, in samples.
     */
    float correction(const float symbol, const float middle,
                     const float previous, const float zero,
                     const float outer) const;

private:
    float gain; ///< Correction for a unit error, in samples.
};

} // namespace Modem

#endif // MODEM_GARDNER_TED_H
