/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_MODEM_MODULATOR_H
#define P25_MODEM_MODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/P25/modem/Constants.hpp"
#include "protocols/modem/FskModulator.hpp"
#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * Modulator device for P25 Phase 1 (C4FM): the FSK modulator at 10
 * samples/symbol with the TIA-102 C4FM transmit filter at 48 kHz (Nyquist
 * raised cosine, beta = 0.2, times the x/sin(x) shaping filter that
 * pre-compensates the receiver's integrate-and-dump).
 */
class Modulator
{
public:
    /**
     * Constructor.
     */
    Modulator();

    /**
     * Destructor.
     */
    ~Modulator();

    /**
     * Send the symbols to a physical layer outside the MCU in place of the
     * baseband, before init().
     *
     * @param sink: the sink, which must outlive the modulator, or nullptr
     * for the baseband.
     */
    void setSymbolSink(Modem::SymbolSink *sink);

    /**
     * Tell whether the symbol sink ended the transmission on an error: the
     * frames sent since were dropped.
     *
     * @return true if it did, false without a sink.
     */
    bool failed() const;

    /**
     * Allocate buffers for baseband audio generation and initialise modulator.
     */
    void init();

    /**
     * Forcefully shutdown modulator and deallocate data buffers.
     */
    void terminate();

    /**
     * Start the modulator.
     *
     * @return true if the modulator has been successfully started.
     */
    bool start();

    /**
     * Transmission preamble patterns. EFJ is the unmodulated carrier (level
     * 0, zero deviation) a factory EF Johnson subscriber transmits before
     * the frame sync - measured off air, spectrum-verified. Kenwood is the
     * official +3,+3,-3,-3 square wave, TIA the alternating +3/-3 preamble.
     * All are zero-mean.
     */
    static constexpr int8_t PREAMBLE_EFJ[1] = { 0 };
    static constexpr int8_t PREAMBLE_TIA[2] = { +3, -3 };
    static constexpr int8_t PREAMBLE_KENWOOD[4] = { +3, +3, -3, -3 };

    /**
     * Send a transmission preamble made of symbolCount symbols from the
     * given pattern.
     */
    void sendPreamble(const int8_t *pattern, size_t patternLen,
                      size_t symbolCount);

    /**
     * Send a 180 ms transmission preamble (alternating +3/-3 symbols).
     */
    void sendPreamble();

    /**
     * Generate and transmit the baseband signal obtained by 4FSK modulation
     * of a data unit. Units of any length are accepted (HDU 99 bytes, LDU
     * 216, TDU 18 ...): symbols are queued and the baseband is emitted in
     * fixed chunks, so the stream across consecutive units is continuous.
     * The last partial chunk is emitted, padded, by stop().
     *
     * @param data: raw frame bytes, frame sync first.
     * @param bytes: frame length.
     */
    void sendFrame(const uint8_t *data, const size_t bytes);

    /**
     * Send one 216-byte frame (an LDU).
     *
     * @param frame: P25 frame to be sent.
     */
    void sendFrame(const frame_t &frame)
    {
        sendFrame(frame.data(), frame.size());
    }

    /**
     * Terminate baseband transmission.
     */
    void stop();

    /**
     * Invert baseband signal phase before output.
     *
     * @param status: if set to true signal phase is inverted.
     */
    void invertPhase(const bool status);

    /**
     * Give the baseband to a function as well, a chunk at a time, for a
     * host to see it.
     *
     * @param sink: the function, or nullptr for none.
     * @param context: pointer handed to the function.
     */
    void setSampleSink(Modem::BasebandOutput::SampleSink sink, void *context);

    static constexpr size_t TX_SAMPLE_RATE = 48000;
    static constexpr size_t SAMPLES_PER_SYMBOL = TX_SAMPLE_RATE / SYMBOL_RATE;
    static constexpr size_t FRAME_SAMPLES = FRAME_SYMBOLS * SAMPLES_PER_SYMBOL;
    static constexpr size_t CHUNK_SYMBOLS = FRAME_SYMBOLS / 2;
    static constexpr size_t CHUNK_SAMPLES = FRAME_SAMPLES / 2;

    /*
     * Output scaling. The outer level is the baseband level, in stream
     * counts, of a steady run of +3 symbols: the +1800 Hz outer deviation
     * as seen at a receiver's integrate-and-dump output. Measured on air
     * (CS7000P, HR_C6000 LINE_IN, deviation coefficient 0x25): 17280
     * counts radiate 1948 Hz, i.e. 8.9 counts/Hz, so spec deviation is
     * ~16000 counts on that path.
     *
     * C4FM transitions overshoot the outer level by up to 2.44x, so the
     * peaks saturate above ~13400 counts. Measured and simulated, this is
     * harmless at spec deviation: 0.1% of the samples clip, the symbol
     * clusters through the TIA receive filter are as tight as a factory
     * radio's and the adjacent-channel power is unchanged. setLevel()
     * sets the level at run time from the TX level setting.
     */
    static constexpr float DEFAULT_OUTER_LEVEL = 16000.0f;

    /**
     * Set the outer symbol level of the generated baseband.
     *
     * @param outerLevel: steady +3 level, in stream counts.
     */
    void setLevel(const float outerLevel);

private:
    static constexpr size_t PULSE_TAPS = 131;

    /**
     * Chunks are half an LDU long to bound the double-buffer size (full-LDU
     * double buffering would cost 34 kB on RAM-constrained targets).
     */
    Modem::FskModulator<CHUNK_SYMBOLS, SAMPLES_PER_SYMBOL, PULSE_TAPS> modulator;
};

} /* P25 */

#endif /* P25_MODEM_MODULATOR_H */
