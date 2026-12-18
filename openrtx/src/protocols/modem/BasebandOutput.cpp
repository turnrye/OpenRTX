/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/BasebandOutput.hpp"

#include <cstring>

using namespace Modem;

BasebandOutput::BasebandOutput() :
    idleBuffer(nullptr), chunkSamples(0), sampleSink(nullptr),
    sinkContext(nullptr), outStream(-1), outPath(-1), txRunning(false)
{
}

BasebandOutput::~BasebandOutput()
{
    terminate();
}

void BasebandOutput::init(const size_t chunkSamples)
{
    this->chunkSamples = chunkSamples;
    buffer = std::make_unique<stream_sample_t[]>(2 * chunkSamples);
    idleBuffer = buffer.get();
    outStream = -1;
    outPath = -1;
    txRunning = false;
}

void BasebandOutput::terminate()
{
    // Terminate an ongoing stream, if present
    if (txRunning) {
        audioStream_terminate(outStream);
        txRunning = false;
    }

    // Always ensure that outgoing audio path is closed
    audioPath_release(outPath);

    buffer.reset();
    idleBuffer = nullptr;
}

bool BasebandOutput::start(const uint32_t sampleRate)
{
    if (txRunning)
        return true;

#ifndef PLATFORM_LINUX
    outPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (outPath < 0)
        return false;

    /*
     * The stream plays its active half as soon as it starts, and that half
     * still holds the end of the last transmission, its terminator in it.
     */
    memset(buffer.get(), 0x00, 2 * chunkSamples * sizeof(stream_sample_t));

    outStream = audioStream_start(outPath, buffer.get(), 2 * chunkSamples,
                                  sampleRate, STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (outStream < 0)
        return false;

    idleBuffer = outputStream_getIdleBuffer(outStream);
#else
    // The emulator has no transmitter: its baseband goes to the sink only
    (void)sampleRate;
#endif

    txRunning = true;

    return true;
}

void BasebandOutput::send()
{
    if (sampleSink)
        sampleSink(idleBuffer, chunkSamples, sinkContext);

#ifndef PLATFORM_LINUX
    if (txRunning == false)
        return;
    if (audioPath_getStatus(outPath) != PATH_OPEN)
        return;

    outputStream_sync(outStream, true);
    idleBuffer = outputStream_getIdleBuffer(outStream);
#endif
}

void BasebandOutput::stop()
{
    if (txRunning == false)
        return;

    audioStream_stop(outStream);
    txRunning = false;
    idleBuffer = buffer.get();
    audioPath_release(outPath);
}

void BasebandOutput::setSampleSink(SampleSink sink, void *context)
{
    sampleSink = sink;
    sinkContext = context;
}
