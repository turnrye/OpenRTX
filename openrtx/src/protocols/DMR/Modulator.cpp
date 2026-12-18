/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2009-2017,2020 Jonathan Naylor G4KLX
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/Modulator.hpp"
#include "protocols/modem/Fsk4.hpp"

using namespace DMR;

constexpr uint32_t Modulator::SAMPLE_RATE;
constexpr size_t Modulator::SAMPLES_PER_SYMBOL;
constexpr size_t Modulator::CHUNK_SYMBOLS;
constexpr size_t Modulator::PULSE_TAPS;
constexpr size_t Modulator::CHUNK_SAMPLES;

/*
 * Root raised cosine, roll-off 0.2, spanning 8 symbols at 10 samples per
 * symbol, rcosdesign(0.2, 8, 10, 'sqrt'), MMDVM's DMR transmit filter at
 * twice its rate. Scaled so that a long run of a symbol s gives a level of
 * s * 5896, a +3 symbol a deviation of 1944 Hz on the Retevis C62 (Lieven
 * AI5US's calibration).
 */
const std::array<float, Modulator::PULSE_TAPS> Modulator::PULSE = {
    163,   114,  42,   -45,   -138,  -227,  -298,  -340, -345,  -307,  -225,
    -105,  46,   210,  371,   507,   600,   632,   591,  472,   278,   22,
    -275,  -585, -874, -1104, -1239, -1247, -1103, -792, -314,  321,   1087,
    1946,  2850, 3747, 4579,  5292,  5840,  6184,  6301, 6184,  5840,  5292,
    4579,  3747, 2850, 1946,  1087,  321,   -314,  -792, -1103, -1247, -1239,
    -1104, -874, -585, -275,  22,    278,   472,   591,  632,   600,   507,
    371,   210,  46,   -105,  -225,  -307,  -345,  -340, -298,  -227,  -138,
    -45,   42,   114,  163,
};

/* The taps carry the level: a symbol is an impulse of its value */
static constexpr float SYMBOL_GAIN = 1.0f;

Modulator::Modulator() :
    modulator(PULSE, SAMPLE_RATE, SYMBOL_GAIN), chunkCallback(nullptr),
    chunkContext(nullptr), chunks(0)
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
    chunks = 0;
    return modulator.start();
}

void Modulator::stop()
{
    modulator.stop();
}

void Modulator::sendBurst(const uint8_t *burst)
{
    sendOctets(burst, BURST_BYTES);
}

void Modulator::sendOctets(const uint8_t *octets, const size_t count)
{
    for (size_t i = 0; i < count; i++) {
        for (const int8_t symbol : Modem::byteToSymbols(octets[i]))
            send(symbol);
    }
}

void Modulator::sendCarrier(const size_t count)
{
    for (size_t i = 0; i < count; i++)
        send(0);
}

void Modulator::send(const int8_t symbol)
{
    modulator.send(symbol);
    if (modulator.pendingSymbols() != 0)
        return;

    chunks++;
    if (chunkCallback != nullptr)
        chunkCallback(chunkContext, (chunks - 1) * CHUNK_SAMPLES);
}

uint32_t Modulator::samplesSent() const
{
    return (chunks * CHUNK_SAMPLES)
         + (modulator.pendingSymbols() * SAMPLES_PER_SYMBOL);
}

void Modulator::invertPhase(const bool invert)
{
    modulator.invertPhase(invert);
}

void Modulator::setSampleSink(Modem::BasebandOutput::SampleSink sink,
                              void *context)
{
    modulator.setSampleSink(sink, context);
}

void Modulator::setChunkCallback(ChunkCallback callback, void *context)
{
    chunkCallback = callback;
    chunkContext = context;
}
