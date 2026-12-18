/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_SYNCHRONIZER_H
#define MODEM_SYNCHRONIZER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "protocols/modem/Correlator.hpp"

namespace Modem
{

/**
 * Find the correlation peaks of a syncword and the sampling phase they
 * give, from the output of a Correlator.
 */
class Synchronizer
{
public:
    /**
     * Most samples per symbol a synchroniser handles.
     */
    static constexpr size_t MAX_SPS = 10;

    /**
     * Constructor.
     */
    Synchronizer();

    /**
     * Destructor.
     */
    ~Synchronizer();

    /**
     * Set the target syncword and clear the state.
     *
     * @param syncword: symbols of the target syncword, as many as the
     * correlator's; the synchroniser keeps the pointer.
     * @param samplesPerSymbol: samples per symbol, at most MAX_SPS.
     */
    void init(const int8_t *syncword, const size_t samplesPerSymbol);

    /**
     * Clear the correlation history and the last sampling index.
     */
    void reset();

    /**
     * Perform an update step of the synchroniser.
     *
     * @param correlator: correlator holding the latest samples.
     * @param phase: sampling phase of the latest sample, from 0 to the
     * samples per symbol less one.
     * @param posTh: threshold to detect a positive correlation peak.
     * @param negTh: threshold to detect a negative correlation peak.
     * @return +1 if a positive correlation peak has been found, -1 if a
     * negative correlation peak has been found and zero otherwise.
     */
    int8_t update(const Correlator &correlator, const size_t phase,
                  const int32_t posTh, const int32_t negTh);

    /**
     * Get the best sampling index of the last correlation peak found.
     * Meaningful only when update() returned a value different from zero.
     *
     * @return the optimal sampling index.
     */
    size_t samplingIndex() const
    {
        return sampIndex;
    }

    /**
     * @return the correlation value at the last peak found.
     */
    int32_t peakValue() const
    {
        return history[sampIndex];
    }

    /**
     * Estimate the position of the true correlation peak relative to the
     * sampling index, in samples, by parabolic interpolation of the
     * correlation values at the sampling index and its two neighbours.
     * Meaningful only right after update() reported a peak.
     *
     * @return fractional offset in the range [-0.5, 0.5].
     */
    float fractionalOffset() const;

private:
    const int8_t *syncword;               ///< Target syncword
    std::array<int32_t, MAX_SPS> values;  ///< Correlation history
    std::array<int32_t, MAX_SPS> history; ///< Correlation at every phase
    size_t sps;                           ///< Samples per symbol
    bool triggered;                       ///< Peak found
    uint8_t sampIndex;                    ///< Optimal sampling point
};

} // namespace Modem

#endif // MODEM_SYNCHRONIZER_H
