/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/M17/Modulator.hpp"
#include "protocols/M17/DSP.hpp"
#include "protocols/modem/Fsk4.hpp"

#if defined(PLATFORM_LINUX)
#include <stdio.h>
#endif

using namespace M17;

#if defined(PLATFORM_LINUX)
/**
 * Append the emulator's baseband to a file, in place of a transmitter.
 *
 * @param samples: baseband samples.
 * @param count: number of samples.
 * @param context: unused.
 */
static void writeBaseband(const int16_t *samples, size_t count, void *context)
{
    (void)context;

    FILE *outfile = fopen("/tmp/m17_output.raw", "ab");
    if (outfile == NULL)
        return;

    fwrite(samples, sizeof(samples[0]), count, outfile);
    fclose(outfile);
}
#endif

Modulator::Modulator() : modulator(rrc_taps_48k, TX_SAMPLE_RATE, RRC_GAIN)
{
}

Modulator::~Modulator()
{
}

void Modulator::init()
{
    modulator.init();
#if defined(PLATFORM_LINUX)
    modulator.setSampleSink(writeBaseband, nullptr);
#endif
}

void Modulator::terminate()
{
    modulator.terminate();
}

bool Modulator::start()
{
    return modulator.start();
}

void Modulator::sendPreamble()
{
    // Alternated +3 and -3 symbols
    static constexpr int8_t PREAMBLE[] = { +3, -3 };

    modulator.sendPattern(PREAMBLE, sizeof(PREAMBLE), PREAMBLE_SYMBOLS);
}

void Modulator::sendFrame(const frame_t &frame)
{
    for (const uint8_t byte : frame) {
        for (const int8_t symbol : Modem::byteToSymbols(byte))
            modulator.send(symbol);
    }
}

void Modulator::stop()
{
    modulator.stop();
}

void Modulator::invertPhase(const bool status)
{
    modulator.invertPhase(status);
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
