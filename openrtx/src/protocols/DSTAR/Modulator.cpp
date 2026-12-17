/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DSTAR/Modulator.hpp"
#include "protocols/modem/Gmsk.hpp"

#if defined(PLATFORM_LINUX)
#include <stdio.h>
#include <time.h>
#endif

using namespace DStar;

constexpr uint32_t Modulator::TX_SAMPLE_RATE;
constexpr size_t Modulator::PREAMBLE_BITS;
constexpr size_t Modulator::END_REPEAT;

#if defined(PLATFORM_LINUX)
/// Nanoseconds in a second.
static constexpr int64_t NS_PER_S = 1000000000;

/// Lag behind the real time after which the pace starts again from now: a
/// new transmission.
static constexpr int64_t PACE_RESTART_NS = NS_PER_S / 10;

/**
 * Take as long as a transmitter takes to send samples, as the voice
 * encoded meanwhile comes in real time: wait until the time they end at.
 *
 * @param count: number of samples.
 */
static void pace(const size_t count)
{
    static int64_t deadline = 0;

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t nowNs = (now.tv_sec * NS_PER_S) + now.tv_nsec;
    if ((nowNs - deadline) > PACE_RESTART_NS)
        deadline = nowNs;

    deadline += (static_cast<int64_t>(count) * NS_PER_S)
              / Modulator::TX_SAMPLE_RATE;

    // A relative sleep to the deadline: macOS has no clock_nanosleep()
    const int64_t left = deadline - nowNs;
    if (left > 0) {
        struct timespec wait;
        wait.tv_sec = static_cast<time_t>(left / NS_PER_S);
        wait.tv_nsec = static_cast<long>(left % NS_PER_S);
        nanosleep(&wait, nullptr);
    }
}

/**
 * Append the emulator's baseband to a file, in place of a transmitter, at
 * a transmitter's pace.
 *
 * @param samples: baseband samples.
 * @param count: number of samples.
 * @param context: unused.
 */
static void writeBaseband(const int16_t *samples, size_t count, void *context)
{
    (void)context;

    FILE *outfile = fopen("/tmp/dstar_output.raw", "ab");
    if (outfile != NULL) {
        fwrite(samples, sizeof(samples[0]), count, outfile);
        fclose(outfile);
    }

    pace(count);
}
#endif

Modulator::Modulator() :
    modulator(Modem::GMSK_TX_TAPS_48K, TX_SAMPLE_RATE, DEFAULT_LEVEL)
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
    for (size_t i = 0; i < (PREAMBLE_BITS / 8); i++)
        sendBits(&PREAMBLE_BYTE, 8);

    sendBits(FRAME_SYNC.data(), FRAME_SYNC_BITS);
}

void Modulator::sendHeader(const codedHeader_t &header)
{
    sendBits(header.data(), HEADER_CODED_BITS);
}

void Modulator::sendFrame(const frame_t &frame)
{
    sendBits(frame.data(), FRAME_BITS);
}

void Modulator::sendEnd()
{
    for (size_t i = 0; i < END_REPEAT; i++)
        sendBits(END_SYNC.data(), END_SYNC.size() * 8);
}

void Modulator::stop()
{
    modulator.stop();
}

void Modulator::invertPhase(const bool status)
{
    modulator.invertPhase(status);
}

void Modulator::setLevel(const float level)
{
    // The pulse's taps add up to one at each phase: a run of ones settles
    // at the gain
    modulator.setGain(level);
}

void Modulator::setSampleSink(Modem::BasebandOutput::SampleSink sink,
                              void *context)
{
    modulator.setSampleSink(sink, context);
}

void Modulator::sendBits(const uint8_t *data, const size_t bits)
{
    for (size_t i = 0; i < bits; i++) {
        const bool one = ((data[i / 8] >> (i % 8)) & 1u) != 0;
        modulator.send(one ? +1 : -1);
    }
}

void Modulator::setSymbolSink(Modem::SymbolSink *sink)
{
    modulator.setSymbolSink(sink);
}

bool Modulator::failed() const
{
    return modulator.failed();
}
