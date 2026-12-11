/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CALIBINFO_DQPSK_H
#define CALIBINFO_DQPSK_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Number of values in a table of struct dqpskCalibration: two for each of
 * the 4^5 runs of five symbols.
 */
#define DQPSK_TABLE_SIZE 2048

/**
 * What a pi/4-DQPSK demodulator needs to know about the receiver it works
 * behind: see Modem::DqpskDemodulator and Modem::MlseDetector. These are
 * properties of a radio's IF filter and FM detector, measured on it, not of
 * a mode. tests/platform/dqpsk_caltable.cpp makes them from a capture of
 * the receiver's baseband; radio_rxCalibration() hands them out.
 */
struct dqpskCalibration {
    const int16_t *table; ///< DQPSK_TABLE_SIZE expected observations.
    const int16_t *below; ///< The same, carrier offsetStepHz below centre.
    const int16_t *above; ///< The same, carrier offsetStepHz above centre.
    uint32_t hzPerLsbQ16; ///< Deviation of one baseband LSB, Hz, Q16.
    int16_t offsetStepHz; ///< Carrier offset of the tables either side.

    /**
     * What the carrier offset found between the tables is multiplied by,
     * Q8: the fit of a real receiver's tables does not grow as a parabola
     * about its best, and the offset read falls short of the true one by
     * as much as the tables tell. 256 where it does not.
     */
    uint16_t offsetGainQ8;

    /**
     * What the baseband reads, as a deviation, on a carrier that is exactly
     * on frequency: the offset of the FM detector and of what follows it.
     * It is not a carrier offset and the demodulator does not take it for
     * one; it only starts from here.
     */
    int16_t biasHz;

    /**
     * Weights, Q12, that make the best guess of a symbol's phase change out
     * of six phase changes over half a symbol in a row, without knowing its
     * neighbours. The watch for bursts uses it.
     */
    int16_t burstTaps[6];

    /**
     * Samples at 48 kHz the signal takes from the antenna to the baseband
     * the demodulator reads: the IF filter and what follows the detector.
     * A slot is told to have started that much earlier than the
     * demodulator sees it, which keeps a transmitter in time with it.
     */
    int16_t frontDelay;
};

#ifdef __cplusplus
}
#endif

#endif /* CALIBINFO_DQPSK_H */
