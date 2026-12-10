/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_CORRELATOR_H
#define MODEM_CORRELATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>
#include <utility>

namespace Modem
{

/**
 * Cross-correlation between a stream of signed 16-bit samples and a known
 * syncword. The past samples live in storage given by the owner, sized
 * for the syncword at init(), so that one class serves every mode.
 */
class Correlator
{
public:
    /**
     * Constructor.
     */
    Correlator();

    /**
     * Destructor.
     */
    ~Correlator();

    /**
     * Attach the sample storage and clear it.
     *
     * @param storage: storage for symbols * samplesPerSymbol samples.
     * @param symbols: syncword length, in symbols.
     * @param samplesPerSymbol: samples per symbol.
     */
    void init(int16_t *storage, const size_t symbols,
              const size_t samplesPerSymbol);

    /**
     * Clear the correlator memory.
     */
    void reset();

    /**
     * Append a new sample to the correlator memory.
     *
     * @param sample: baseband sample.
     */
    void sample(const int16_t sample)
    {
        samples[sampIdx] = sample;
        prevIdx = sampIdx;
        prevPhase = phase;
        sampIdx += 1;
        if (sampIdx == length)
            sampIdx = 0;
        phase += 1;
        if (phase == sps)
            phase = 0;
    }

    /**
     * Compute the convolution product between the samples stored in the
     * correlator memory and a target syncword.
     *
     * @param syncword: syncword symbols, as many as given to init().
     * @return convolution product.
     */
    int32_t convolve(const int8_t *syncword) const;

    /**
     * Return the mean outer deviation of the samples stored in the
     * correlator memory, sampled at a given sampling point. When the
     * sampling point is that of a correlation peak on a syncword made of
     * outer symbols only, this is the outer deviation of the stream.
     *
     * @param samplePoint: sampling point.
     * @return the positive and the negative outer deviation.
     */
    std::pair<int32_t, int32_t> maxDeviation(const uint8_t samplePoint) const;

    /**
     * Access the internal sample memory.
     *
     * @return a pointer to the correlator memory.
     */
    const int16_t *data() const
    {
        return samples;
    }

    /**
     * Get the buffer index at which the last sample has been written.
     *
     * @return index of the last stored sample.
     */
    size_t index() const
    {
        return prevIdx;
    }

    /**
     * Get the index at which the last sample has been written, modulo the
     * number of samples a symbol is made of.
     *
     * @return index of the last stored sample.
     */
    size_t sampleIndex() const
    {
        return prevPhase;
    }

    /**
     * @return the number of samples in the correlator memory.
     */
    size_t size() const
    {
        return length;
    }

private:
    int16_t *samples; ///< Samples' storage
    size_t length;    ///< Samples in the storage
    size_t symbols;   ///< Syncword length, in symbols
    size_t sps;       ///< Samples per symbol
    size_t sampIdx;   ///< Index of the next sample to write
    size_t prevIdx;   ///< Index of the last written sample
    size_t phase;     ///< sampIdx modulo sps
    size_t prevPhase; ///< prevIdx modulo sps
};

} // namespace Modem

#endif // MODEM_CORRELATOR_H
