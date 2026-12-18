/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/BasebandInput.hpp"
#include "core/baseband_capture.h"

using namespace Modem;

BasebandInput::BasebandInput() : blockSamples(0), inStream(-1), inPath(-1)
{
}

BasebandInput::~BasebandInput()
{
    terminate();
}

void BasebandInput::init(const size_t blockSamples)
{
    this->blockSamples = blockSamples;
    buffer = std::make_unique<stream_sample_t[]>(2 * blockSamples);
}

void BasebandInput::terminate()
{
    // Ensure proper termination of baseband sampling
    stop();

    buffer.reset();
}

void BasebandInput::start(const uint32_t sampleRate)
{
    inPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    inStream = audioStream_start(inPath, buffer.get(), 2 * blockSamples,
                                 sampleRate, STREAM_INPUT | BUF_CIRC_DOUBLE);
#ifdef CONFIG_CAT_DEBUG
    basebandCapture_setRate(sampleRate);
#endif
}

void BasebandInput::stop()
{
    audioStream_terminate(inStream);
    audioPath_release(inPath);

    // Stream slots are reused once released: forget both ids
    inStream = -1;
    inPath = -1;
}

dataBlock_t BasebandInput::read()
{
    // Audio path closed, nothing to read
    if (audioPath_getStatus(inPath) != PATH_OPEN)
        return { NULL, 0 };

    dataBlock_t block = inputStream_getData(inStream);
#ifdef CONFIG_CAT_DEBUG
    // Recorded for the debug command ZZBB
    if (block.data != NULL)
        basebandCapture_record(block.data, block.len);
#endif

    return block;
}
