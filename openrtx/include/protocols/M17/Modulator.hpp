/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef M17_MODULATOR_H
#define M17_MODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/M17/Constants.hpp"
#include "protocols/M17/Datatypes.hpp"
#include "protocols/modem/FskModulator.hpp"
#include <cstddef>
#include <cstdint>

namespace M17
{

/**
 * Modulator device for M17 protocol: the FSK modulator with the M17 root
 * raised cosine, a frame at a time.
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
     * Send a 160ms long transmission preamble.
     */
    void sendPreamble();

    /**
     * Generate and transmit the baseband signal obtained by 4FSK modulation of
     * a given block of data.
     *
     * @param frame: M17 frame to be sent.
     */
    void sendFrame(const frame_t &frame);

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
     * Give the baseband to a function as well, a frame at a time, for a host
     * to see it.
     *
     * @param sink: the function, or nullptr for none.
     * @param context: pointer handed to the function.
     */
    void setSampleSink(Modem::BasebandOutput::SampleSink sink, void *context);

private:
    static constexpr size_t TX_SAMPLE_RATE = 48000;
    static constexpr size_t SAMPLES_PER_SYMBOL = TX_SAMPLE_RATE / SYMBOL_RATE;
    static constexpr size_t PREAMBLE_SYMBOLS = 4 * FRAME_SYMBOLS;
    static constexpr size_t RRC_TAPS = 81;
    static constexpr float RRC_GAIN = 23000.0f;

    /// A frame is a chunk: one goes out for every frame sent.
    Modem::FskModulator<FRAME_SYMBOLS, SAMPLES_PER_SYMBOL, RRC_TAPS> modulator;
};

} /* M17 */

#endif /* M17_MODULATOR_H */
