/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_MODULATOR_H
#define DSTAR_MODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DSTAR/Constants.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/modem/FskModulator.hpp"
#include <cstddef>
#include <cstdint>

namespace DStar
{

/**
 * D-STAR GMSK modulator: the FSK modulator with a Gaussian pulse of BT 0.5,
 * one bit a symbol, 10 samples a bit at 48 kHz. A transmission is the bit
 * sync, the frame sync, the coded header, the frames, then the end pattern.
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
     * Allocate the baseband buffers and initialise the modulator.
     */
    void init();

    /**
     * Forcefully shut the modulator down and free the baseband buffers.
     */
    void terminate();

    /**
     * Start a transmission.
     *
     * @return true if the modulator runs.
     */
    bool start();

    /**
     * Send the bit sync and the frame sync that come before the header.
     */
    void sendPreamble();

    /**
     * Send the coded radio header.
     *
     * @param header: header after its FEC.
     */
    void sendHeader(const codedHeader_t &header);

    /**
     * Send a frame.
     *
     * @param frame: frame.
     */
    void sendFrame(const frame_t &frame);

    /**
     * Send the end of transmission pattern.
     */
    void sendEnd();

    /**
     * End the transmission once the bits queued have gone out.
     */
    void stop();

    /**
     * Turn the baseband over before it goes out.
     *
     * @param status: true to invert.
     */
    void invertPhase(const bool status);

    /**
     * Set the deviation of the baseband.
     *
     * @param level: level of a steady run of ones, in stream counts.
     */
    void setLevel(const float level);

    /**
     * Give the baseband to a function as well, a chunk at a time, for a
     * host to see it.
     *
     * @param sink: the function, or nullptr for none.
     * @param context: pointer handed to the function.
     */
    void setSampleSink(Modem::BasebandOutput::SampleSink sink, void *context);

    static constexpr uint32_t TX_SAMPLE_RATE = 48000;
    static constexpr size_t SAMPLES_PER_SYMBOL = TX_SAMPLE_RATE / SYMBOL_RATE;

    /// Bits of bit sync before the frame sync: 100 ms, MMDVM's default.
    static constexpr size_t PREAMBLE_BITS = 480;

    /// Times the end pattern is sent, as MMDVM does.
    static constexpr size_t END_REPEAT = 3;

    /**
     * Default level of a steady run of ones, for the 1.2 kHz deviation of
     * D-STAR: half the level of a steady run of M17's +3 symbols, which
     * deviate 2.4 kHz and leave the M17 modulator at about 21840 counts.
     */
    static constexpr float DEFAULT_LEVEL = 10920.0f;

private:
    /**
     * Send bits, in the order of the air.
     *
     * @param data: bits, the first in the least significant bit of byte 0.
     * @param bits: number of bits.
     */
    void sendBits(const uint8_t *data, const size_t bits);

    static constexpr size_t PULSE_TAPS = 31;

    /// A chunk is a frame: 20 ms.
    Modem::FskModulator<FRAME_BITS, SAMPLES_PER_SYMBOL, PULSE_TAPS> modulator;
};

} /* DStar */

#endif /* DSTAR_MODULATOR_H */
