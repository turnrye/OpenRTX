/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_MLSE_DETECTOR_H
#define MODEM_MLSE_DETECTOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/modem/ModemProfile.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace Modem
{

/**
 * One detected symbol.
 */
struct mlseSymbol {
    uint32_t residual; ///< Squared error of the symbol, scaled as metrics.
    int16_t error[2];  ///< Observations minus their expected values.
    int8_t soft[2];    ///< Soft bits, first bit first, above zero for a 1.
    uint8_t symbol;    ///< Index 0..3: phase change -3, -1, +1, +3 pi/4.
};

/**
 * Sequence detector for pi/4-DQPSK seen through a narrow IF filter and an FM
 * discriminator.
 *
 * The filter spreads each symbol over its neighbours, and the limiter that
 * follows makes that spreading depend on the symbols themselves: no linear
 * equaliser undoes it. Instead, a table holds what the receiver sees for
 * every run of five symbols: the phase change over the first and over the
 * second half of the middle one. A Viterbi search then finds the symbol
 * sequence whose expected observations are closest to the received ones.
 *
 * The search keeps 16 states, the last two symbols. The two older symbols of
 * a pattern are read from each state's own survivor. The table is loaded
 * from a calibration and then follows the receiver, by moving the entry of
 * each detected pattern towards what was observed.
 *
 * Angles are 16-bit with 2 pi = 65536, so that differences wrap by
 * themselves.
 */
class MlseDetector
{
public:
    static constexpr size_t PATTERNS = 1024;  ///< 4^5 symbol patterns.
    static constexpr size_t OBSERVATIONS = 2; ///< Per symbol.
    static constexpr size_t TABLE_SIZE = PATTERNS * OBSERVATIONS;
    static constexpr size_t LATENCY = 28;     ///< Symbols from in to out.

    /**
     * Constructor.
     */
    MlseDetector();

    /**
     * Destructor.
     */
    ~MlseDetector();

    /**
     * Allocate the working table and load it.
     *
     * @param calibration: TABLE_SIZE expected observations: for pattern p,
     * whose oldest symbol is in its most significant two bits, entries
     * 2 p and 2 p + 1.
     */
    void init(const int16_t *calibration);

    /**
     * Free the working table.
     */
    void terminate();

    /**
     * Forget the received signal. The table is kept.
     */
    void reset();

    /**
     * Load the calibration table again, dropping what was learnt.
     */
    void reload();

    /**
     * Allow or stop the table following the detected symbols.
     *
     * @param enable: true to let the table adapt.
     */
    void setAdaptation(const bool enable);

    /**
     * Process the observations of a symbol.
     *
     * @param first: phase change over the first half of the symbol.
     * @param second: phase change over the second half.
     * @param out: the symbol LATENCY symbols back.
     * @return true when out was written, which is not the case for the first
     * LATENCY calls after a reset.
     */
    bool step(const int16_t first, const int16_t second,
              struct mlseSymbol &out);

    /**
     * Squared error of one symbol against a table other than the working
     * one, scaled as step() scales it. A receiver compares sampling
     * instants, or tables made at different carrier offsets, with it. The
     * working table would not do: it follows the signal, and so agrees with
     * whatever the receiver does at present.
     *
     * @param reference: table of TABLE_SIZE expected observations.
     * @param pattern: pattern of the symbol.
     * @param first: phase change over the first half of the symbol.
     * @param second: phase change over the second half.
     * @return squared error.
     */
    static uint32_t referenceError(const int16_t *reference,
                                   const uint16_t pattern, const int16_t first,
                                   const int16_t second)
    {
        return metric(&reference[2 * pattern], first, second);
    }

    /**
     * @return the pattern of the symbol last written by step().
     */
    uint16_t lastPattern() const
    {
        return outPattern;
    }

    /**
     * @return mean squared error of the detected symbols, a running average.
     */
    uint32_t meanResidual() const
    {
        return residualAvg >> AVG_SHIFT;
    }

    /**
     * Mean squared error of a signal detected at the noise level where its
     * soft bits are of full scale no longer. A receiver can take anything
     * well above as not being a signal at all.
     */
    static constexpr uint32_t RESIDUAL_GOOD = 6000;

    /**
     * The detector as a sequence detector of the modem engine: the context
     * of the hooks is the MlseDetector.
     */
    static const struct seqdet_ops OPS;

private:
    /**
     * Squared wrapped error of an observation pair, scaled to 22 bits.
     */
    static inline uint32_t metric(const int16_t *expected, const int16_t first,
                                  const int16_t second)
    {
        int32_t e0 = static_cast<int16_t>(first - expected[0]);
        int32_t e1 = static_cast<int16_t>(second - expected[1]);
        return static_cast<uint32_t>(e0 * e0 + e1 * e1) >> METRIC_SHIFT;
    }

    /**
     * Soft bits of the symbol in the middle of the window, from the change
     * in metric when that symbol alone is replaced.
     */
    void softOutput(struct mlseSymbol &out);

    static constexpr size_t STATES = 16;
    static constexpr unsigned DEPTH = 24;      ///< Decision delay, symbols.
    static constexpr unsigned SPAN = 2;        ///< Neighbours on each side.
    static constexpr size_t WINDOW = 16;       ///< Decided symbols kept.
    static constexpr size_t OBS_WINDOW = 32;   ///< Observations kept.
    static constexpr unsigned METRIC_SHIFT = 8;
    static constexpr unsigned AVG_SHIFT = 8;   ///< Residual average length.
    static constexpr unsigned ADAPT_SHIFT = 7; ///< Table step, 2^-n.
    static constexpr int32_t SOFT_SCALE = 16;  ///< Soft bit per variance.

    const int16_t *calibration;                ///< The table given to init().
    std::unique_ptr<int16_t[]> table;          ///< Working table.
    std::array<uint32_t, STATES> cost;         ///< Path metrics.
    std::array<uint64_t, STATES> path;       ///< Survivors, newest symbol low.
    std::array<int16_t, 2 * OBS_WINDOW> obs; ///< Observations, a ring.
    std::array<uint8_t, WINDOW> decided;     ///< Decided symbols, a ring.
    uint32_t count;                          ///< Symbols since the reset.
    uint32_t residualAvg;                    ///< Scaled by 2^AVG_SHIFT.
    uint16_t outPattern;                     ///< Pattern of the last output.
    bool adapt;                              ///< The table follows the signal.
};

} /* Modem */

#endif /* MODEM_MLSE_DETECTOR_H */
