/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_MODULATOR_H
#define DMR_MODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DMR/Constants.hpp"
#include "protocols/modem/FskModulator.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace DMR
{

/**
 * The 4FSK transmitter of the software baseband: bursts to a baseband for
 * an FM modulator, root raised cosine shaped, roll-off 0.2, ETSI TS 102
 * 361-1 10.2. The baseband goes out in chunks of 20 ms, three to a TDMA
 * frame: a frame started on a chunk boundary stays on one.
 */
class Modulator
{
public:
    /**
     * Function told of each chunk as the output takes it, to follow the
     * output clock: the chunk starts playing then.
     *
     * @param context: the context given with the function.
     * @param sample: output sample count at the start of the chunk.
     */
    using ChunkCallback = void (*)(void *context, const uint32_t sample);

    static constexpr uint32_t SAMPLE_RATE = 48000; ///< Output rate, Hz.
    static constexpr size_t SAMPLES_PER_SYMBOL = SAMPLE_RATE / SYMBOL_RATE;
    static constexpr size_t CHUNK_SYMBOLS = 96;    ///< Symbols in a chunk.

    /**
     * Constructor.
     */
    Modulator();

    /**
     * Destructor.
     */
    ~Modulator();

    /**
     * Allocate the output buffers.
     */
    void init();

    /**
     * Release the output buffers.
     */
    void terminate();

    /**
     * Start the baseband output.
     *
     * @return true if it started.
     */
    bool start();

    /**
     * Send what is queued, completed with carrier to a whole chunk, and
     * stop the baseband output.
     */
    void stop();

    /**
     * Queue the 132 symbols of a burst. A chunk filled goes out, waiting for
     * the output to take it.
     *
     * @param burst: the burst, BURST_BYTES octets.
     */
    void sendBurst(const uint8_t *burst);

    /**
     * Queue the symbols of octets, four to an octet, such as the CACH a
     * repeater sends before each burst.
     *
     * @param octets: the octets.
     * @param count: number of octets.
     */
    void sendOctets(const uint8_t *octets, const size_t count);

    /**
     * Queue symbols of unmodulated carrier.
     *
     * @param count: number of symbols.
     */
    void sendCarrier(const size_t count);

    /**
     * Tell whether the last symbol queued completed a chunk, which then
     * started on its way out.
     *
     * @return true on a chunk boundary.
     */
    bool chunkBoundary() const
    {
        return modulator.pendingSymbols() == 0;
    }

    /**
     * Turn the baseband over, for a transmitter whose modulator deviates
     * down for a positive level.
     *
     * @param invert: true to invert.
     */
    void invertPhase(const bool invert);

    /**
     * Hand every chunk of baseband to a function as well, as it goes out.
     *
     * @param sink: the function, or nullptr.
     * @param context: its context.
     */
    void setSampleSink(Modem::BasebandOutput::SampleSink sink, void *context);

    /**
     * Have a function told of each chunk the output takes.
     *
     * @param callback: the function, or nullptr.
     * @param context: its context.
     */
    void setChunkCallback(ChunkCallback callback, void *context);

    /**
     * Get the output samples queued since the output started.
     *
     * @return the sample count, the next symbol's first sample.
     */
    uint32_t samplesSent() const;

    static constexpr size_t PULSE_TAPS = 81; ///< Taps of the pulse filter.

private:
    /**
     * Queue a symbol, and tell of the chunk it completes.
     */
    void send(const int8_t symbol);

    static const std::array<float, PULSE_TAPS> PULSE; ///< Pulse shape.
    static constexpr size_t CHUNK_SAMPLES = CHUNK_SYMBOLS * SAMPLES_PER_SYMBOL;

    Modem::FskModulator<CHUNK_SYMBOLS, SAMPLES_PER_SYMBOL, PULSE_TAPS>
        modulator;               ///< Shaping and output.
    ChunkCallback chunkCallback; ///< Told of each chunk.
    void *chunkContext;          ///< Its context.
    uint32_t chunks;             ///< Chunks sent since the start.
};

} // namespace DMR

#endif // DMR_MODULATOR_H
