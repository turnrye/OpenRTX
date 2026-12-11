/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_DQPSK_MODULATOR_H
#define MODEM_DQPSK_MODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>

namespace Modem
{

/**
 * pi/4-DQPSK modulator at 18000 symbols per second with the root raised
 * cosine pulse of TETRA (roll-off 0.35).
 *
 * It gives the signal in two forms. modulate() gives the in-phase and
 * quadrature samples, for a transmitter with an I/Q modulator and a linear
 * amplifier: that is the signal the standard asks for. modulateFm() gives
 * the frequency of the same signal, sample by sample, with its amplitude
 * apart: what a frequency modulator can follow, exactly if the amplifier
 * follows the amplitude too, and as a constant envelope approximation with
 * a wider spectrum if it does not.
 *
 * Symbols without carrier may be mixed with the others: the pulse shapes the
 * rise and the fall of a burst. The output is a symbol period late for each
 * symbol of DELAY.
 */
class DqpskModulator
{
public:
    static constexpr uint32_t SYMBOL_RATE = 18000; ///< Symbols per second.
    static constexpr size_t OVERSAMPLING = 8;      ///< Finest samples a symbol.
    static constexpr size_t DELAY = 4;             ///< Symbols of delay.
    static constexpr int16_t AMPLITUDE = 16384;    ///< Of a lone symbol.

    /**
     * Constructor.
     */
    DqpskModulator();

    /**
     * Destructor.
     */
    ~DqpskModulator();

    /**
     * Set the output rate and reset the modulator.
     *
     * @param decimation: 1 for 144 kHz, 2 for 72 kHz, 3 for 48 kHz.
     */
    void init(const uint8_t decimation);

    /**
     * Forget the symbols sent: carrier off, phase zero.
     */
    void reset();

    /**
     * Number of samples a run of symbols gives, when the count is whole:
     * with a decimation of 3 that takes symbols in threes. Runs of any
     * length may follow each other, each giving the samples that fall in it.
     *
     * @param symbols: number of symbols.
     * @return number of samples.
     */
    size_t samples(const size_t symbols) const
    {
        return (symbols * OVERSAMPLING) / decimation;
    }

    /**
     * Modulate symbols to in-phase and quadrature samples.
     *
     * @param bits: two bits for each symbol, one per byte; NULL for symbols
     * without carrier.
     * @param symbols: number of symbols.
     * @param inPhase: samples(symbols) in-phase samples.
     * @param quadrature: as many quadrature samples.
     * @return number of samples written to each.
     */
    size_t modulate(const uint8_t *bits, const size_t symbols, int16_t *inPhase,
                    int16_t *quadrature);

    /**
     * Modulate symbols to the frequency and the amplitude of the signal.
     *
     * @param bits: two bits for each symbol, one per byte; NULL for symbols
     * without carrier.
     * @param symbols: number of symbols.
     * @param hertz: samples(symbols) frequency samples, in Hz from the
     * carrier.
     * @param amplitude: as many amplitude samples, AMPLITUDE for a lone
     * symbol; NULL if not wanted.
     * @return number of samples written to each.
     */
    size_t modulateFm(const uint8_t *bits, const size_t symbols, int16_t *hertz,
                      int16_t *amplitude);

private:
    /**
     * Take a symbol in and give the samples of the symbol period that is
     * now complete.
     *
     * @param bits: its two bits, or NULL for no carrier.
     * @param inPhase: OVERSAMPLING in-phase samples at the finest rate.
     * @param quadrature: as many quadrature samples.
     */
    void symbol(const uint8_t *bits, int32_t *inPhase, int32_t *quadrature);

    static constexpr size_t SPAN = 2 * DELAY;           ///< Of the pulse.
    static constexpr size_t TAPS = SPAN * OVERSAMPLING; ///< Of the pulse.
    static constexpr float ROLLOFF = 0.35f;
    static constexpr int8_t NO_CARRIER = -1;
    static constexpr int8_t PHASE_STEP[4] = { 1, 3, -1, -3 }; ///< In pi/4.
    static constexpr size_t PHASES = 8;

    std::array<int16_t, TAPS> pulse;    ///< Pulse, AMPLITUDE at its top.
    std::array<int16_t, PHASES> cosine; ///< Of the eight phases, Q14.
    std::array<int8_t, SPAN> history;   ///< Phases of the last symbols.
    size_t newest;                      ///< Index of the newest of them.
    uint8_t phase;                      ///< Phase of the carrier, in pi/4.
    uint8_t decimation;                 ///< Finest samples per sample.
    uint8_t skip;                       ///< Finest samples to the next.
    float lastAngle;                    ///< Of the last finest sample.
    float turn;                         ///< Turn since the last sample.
};

} // namespace Modem

#endif // MODEM_DQPSK_MODULATOR_H
