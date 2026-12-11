/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_BASEBAND_INPUT_H
#define MODEM_BASEBAND_INPUT_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include <cstddef>
#include <cstdint>
#include <memory>

namespace Modem
{

/**
 * The way into a demodulator: baseband samples, a block at a time, from the
 * receiver's discriminator. It holds the two blocks the input stream fills in
 * turn, the stream and its audio path.
 */
class BasebandInput
{
public:
    /**
     * Constructor.
     */
    BasebandInput();

    /**
     * Destructor.
     */
    ~BasebandInput();

    /**
     * Allocate the two blocks.
     *
     * @param blockSamples: number of samples in a block.
     */
    void init(const size_t blockSamples);

    /**
     * Stop sampling and free the blocks.
     */
    void terminate();

    /**
     * Open the audio path from the receiver and start sampling.
     *
     * @param sampleRate: sample rate of the baseband, in Hz.
     */
    void start(const uint32_t sampleRate);

    /**
     * Stop sampling and close the audio path.
     */
    void stop();

    /**
     * Get the next block of samples, blocking until it is full.
     *
     * @return the block, or one without data when the audio path is closed
     * or another thread waits for the block.
     */
    dataBlock_t read();

private:
    std::unique_ptr<stream_sample_t[]> buffer; ///< The two blocks.
    size_t blockSamples;                       ///< Samples in a block.
    streamId inStream;                         ///< Baseband input stream.
    pathId inPath;                             ///< Baseband input path.
};

} /* Modem */

#endif /* MODEM_BASEBAND_INPUT_H */
