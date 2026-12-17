/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_FSK_MODULATOR_H
#define MODEM_FSK_MODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/fir.hpp"
#include "hwconfig.h"
#include "protocols/modem/BasebandOutput.hpp"
#include "protocols/modem/PwmCompensator.hpp"
#include "protocols/modem/SymbolSink.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace Modem
{

/**
 * Modulator for the modes that send a train of symbols as frequency
 * deviations: one impulse per symbol, scaled, through a pulse shaping filter,
 * to the transmitter's modulation input. 4FSK modes (M17, P25) give it
 * symbols of -3, -1, +1 and +3 and their filter; a GMSK mode would give it
 * -1 and +1 and a Gaussian pulse.
 *
 * Symbols are queued and shaped a chunk at a time. A mode picks the chunk for
 * the memory it costs (two chunks of samples) and for how its transmissions
 * divide: a mode with frames of one size makes a chunk a frame.
 *
 * With a SymbolSink, on a target that defines CONFIG_MODEM_SYMBOLS, the
 * symbols go to a physical layer outside the MCU in place of the baseband,
 * and the sink paces the modulator.
 *
 * @tparam CHUNK_SYMBOLS: symbols shaped and sent at once.
 * @tparam SAMPLES_PER_SYMBOL: baseband samples per symbol.
 * @tparam TAPS: number of taps of the pulse shaping filter.
 */
template <size_t CHUNK_SYMBOLS, size_t SAMPLES_PER_SYMBOL, size_t TAPS>
class FskModulator
{
public:
    /// Baseband samples in a chunk.
    static constexpr size_t CHUNK_SAMPLES = CHUNK_SYMBOLS * SAMPLES_PER_SYMBOL;

    /**
     * Constructor.
     *
     * @param taps: pulse shaping filter, at the baseband sample rate. Kept
     * by reference: it must outlive the modulator.
     * @param sampleRate: baseband sample rate, in Hz.
     * @param gain: baseband counts per symbol unit at the filter's input.
     */
    FskModulator(const std::array<float, TAPS> &taps, const uint32_t sampleRate,
                 const float gain) :
        pulse(taps), sink(nullptr), sampleRate(sampleRate), gain(gain),
        pending(0), invert(false)
    {
    }

    /**
     * Destructor.
     */
    ~FskModulator()
    {
    }

    /**
     * Allocate the baseband buffers and initialise the modulator.
     */
    void init()
    {
        if (symbolSink() == nullptr)
            output.init(CHUNK_SAMPLES);

        pending = 0;
#if defined(PLATFORM_MD3x0) || defined(PLATFORM_MDUV3x0)
        pwmComp.reset();
#endif
    }

    /**
     * Forcefully shut the modulator down and free the baseband buffers.
     */
    void terminate()
    {
        if (symbolSink() != nullptr)
            sink->stop();
        else
            output.terminate();
    }

    /**
     * Send the symbols to a physical layer outside the MCU, in place of the
     * baseband, before init().
     *
     * @param sink: the sink, which must outlive the modulator, or nullptr
     * for the baseband.
     */
    void setSymbolSink(SymbolSink *sink)
    {
        this->sink = sink;
    }

    /**
     * Tell whether the symbol sink ended the transmission on an error.
     *
     * @return true if it did, false without a sink.
     */
    bool failed() const
    {
        return (symbolSink() != nullptr) && (sink->error() != 0);
    }

    /**
     * Start a transmission.
     *
     * @return true if the modulator runs.
     */
    bool start()
    {
        if (symbolSink() != nullptr)
            return sink->start();

        if (output.running())
            return true;

        if (output.start(sampleRate) == false)
            return false;

        pending = 0;
        pulse.reset();

        return true;
    }

    /**
     * Tell whether a transmission is in progress.
     *
     * @return true between start() and stop().
     */
    bool running() const
    {
        if (symbolSink() != nullptr)
            return sink->running();

        return output.running();
    }

    /**
     * Queue a symbol. A chunk goes out, blocking until the one before it
     * has, whenever CHUNK_SYMBOLS symbols are queued.
     *
     * @param symbol: the symbol.
     */
    void send(const int8_t symbol)
    {
        if (symbolSink() != nullptr) {
            sink->send(invert ? -symbol : symbol);
            return;
        }

        symbols[pending] = symbol;
        pending += 1;

        if (pending == CHUNK_SYMBOLS) {
            shapeChunk();
            pending = 0;
        }
    }

    /**
     * Queue a pattern of symbols, repeated: a preamble.
     *
     * @param pattern: the pattern.
     * @param length: number of symbols in the pattern.
     * @param count: number of symbols to queue.
     */
    void sendPattern(const int8_t *pattern, const size_t length,
                     const size_t count)
    {
        for (size_t i = 0; i < count; i++)
            send(pattern[i % length]);
    }

    /**
     * Get the number of symbols queued short of a chunk.
     *
     * @return symbols waiting for a chunk to fill.
     */
    size_t pendingSymbols() const
    {
        return pending;
    }

    /**
     * End the transmission: symbols still queued go out in a last chunk, the
     * rest of it without deviation, and the chunk playing ends before the
     * output stops.
     */
    void stop()
    {
        if (symbolSink() != nullptr) {
            sink->stop();
            return;
        }

        if (output.running() == false)
            return;

        while (pending != 0)
            send(0);

        output.stop();
#if defined(PLATFORM_MD3x0) || defined(PLATFORM_MDUV3x0)
        pwmComp.reset();
#endif
    }

    /**
     * Turn the baseband over before it goes out, for a transmitter whose
     * modulation input lowers the frequency with a positive level.
     *
     * @param status: true to invert.
     */
    void invertPhase(const bool status)
    {
        invert = status;
    }

    /**
     * Set the level of the baseband.
     *
     * @param gain: baseband counts per symbol unit at the filter's input.
     */
    void setGain(const float gain)
    {
        this->gain = gain;
    }

    /**
     * Give every chunk of baseband to a function as well, for a host to see
     * it.
     *
     * @param sink: the function, or nullptr for none.
     * @param context: pointer handed to the function.
     */
    void setSampleSink(BasebandOutput::SampleSink sink, void *context)
    {
        output.setSampleSink(sink, context);
    }

private:
    /**
     * @return the symbol sink, nullptr for the baseband or on a target
     * that does not build them.
     */
    SymbolSink *symbolSink() const
    {
#ifdef CONFIG_MODEM_SYMBOLS
        return sink;
#else
        return nullptr;
#endif
    }

    /**
     * Shape the chunk of symbols queued into baseband and send it.
     */
    void shapeChunk()
    {
        stream_sample_t *chunk = output.chunk();

        memset(chunk, 0x00, CHUNK_SAMPLES * sizeof(stream_sample_t));
        for (size_t i = 0; i < CHUNK_SYMBOLS; i++)
            chunk[i * SAMPLES_PER_SYMBOL] = symbols[i];

        for (size_t i = 0; i < CHUNK_SAMPLES; i++) {
            float elem = static_cast<float>(chunk[i]);
            elem = pulse(elem * gain);
#if defined(PLATFORM_MD3x0) || defined(PLATFORM_MDUV3x0)
            elem = pwmComp(elem);
#endif
            if (invert)
                elem = 0.0f - elem;

            // Limit, never wrap: a wrapped peak turns a symbol over
            if (elem > INT16_MAX)
                elem = INT16_MAX;
            if (elem < INT16_MIN)
                elem = INT16_MIN;

            chunk[i] = static_cast<stream_sample_t>(elem);
        }

        output.send();
    }

    Fir<float, TAPS> pulse;                    ///< Pulse shaping filter.
    BasebandOutput output;                     ///< Baseband on its way out.
    SymbolSink *sink;                          ///< Symbols on their way out.
    std::array<int8_t, CHUNK_SYMBOLS> symbols; ///< Symbols queued.
    uint32_t sampleRate;                       ///< Baseband sample rate, Hz.
    float gain;                                ///< Counts per symbol unit.
    size_t pending;                            ///< Number of symbols queued.
    bool invert;                               ///< Turn the baseband over.

#if defined(PLATFORM_MD3x0) || defined(PLATFORM_MDUV3x0)
    PwmCompensator pwmComp; ///< Undoes the PWM output's lowpass.
#endif
};

} /* Modem */

#endif /* MODEM_FSK_MODULATOR_H */
