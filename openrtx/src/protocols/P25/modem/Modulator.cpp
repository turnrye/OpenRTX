/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/Modulator.hpp"
#include "protocols/P25/modem/DSP.hpp"
#include "protocols/modem/Fsk4.hpp"

using namespace P25;

constexpr int8_t Modulator::PREAMBLE_EFJ[1];
constexpr int8_t Modulator::PREAMBLE_TIA[2];
constexpr int8_t Modulator::PREAMBLE_KENWOOD[4];

/**
 * Get the gain that puts a steady run of +3 symbols at a level: the pulse
 * has unity gain at DC, and a symbol is one impulse every SAMPLES_PER_SYMBOL
 * samples.
 *
 * @param outerLevel: steady +3 level, in stream counts.
 * @param samplesPerSymbol: baseband samples per symbol.
 * @return counts per symbol unit at the filter's input.
 */
static float gainOf(const float outerLevel, const size_t samplesPerSymbol)
{
    return outerLevel * samplesPerSymbol / 3.0f;
}

Modulator::Modulator() :
    modulator(tx_pulse_48k, TX_SAMPLE_RATE,
              gainOf(DEFAULT_OUTER_LEVEL, SAMPLES_PER_SYMBOL))
{
}

Modulator::~Modulator()
{
}

void Modulator::init()
{
    modulator.init();
}

void Modulator::terminate()
{
    modulator.terminate();
}

bool Modulator::start()
{
    return modulator.start();
}

void Modulator::sendPreamble(const int8_t *pattern, const size_t patternLen,
                             const size_t symbolCount)
{
    modulator.sendPattern(pattern, patternLen, symbolCount);
}

void Modulator::sendPreamble()
{
    sendPreamble(PREAMBLE_TIA, sizeof(PREAMBLE_TIA), FRAME_SYMBOLS);
}

void Modulator::sendFrame(const uint8_t *data, const size_t bytes)
{
    for (size_t i = 0; i < bytes; i++) {
        for (const int8_t symbol : Modem::byteToSymbols(data[i]))
            modulator.send(symbol);
    }
}

void Modulator::stop()
{
    if (modulator.running() == false)
        return;

    // Pad the last chunk with the preamble pattern; this also plays out the
    // shaping filter's tail.
    while (modulator.pendingSymbols() != 0)
        modulator.send((modulator.pendingSymbols() & 1) ? -3 : +3);

    modulator.stop();
}

void Modulator::invertPhase(const bool status)
{
    modulator.invertPhase(status);
}

void Modulator::setLevel(const float outerLevel)
{
    modulator.setGain(gainOf(outerLevel, SAMPLES_PER_SYMBOL));
}

void Modulator::setSampleSink(Modem::BasebandOutput::SampleSink sink,
                              void *context)
{
    modulator.setSampleSink(sink, context);
}

void Modulator::setSymbolSink(Modem::SymbolSink *sink)
{
    modulator.setSymbolSink(sink);
}

bool Modulator::failed() const
{
    return modulator.failed();
}
