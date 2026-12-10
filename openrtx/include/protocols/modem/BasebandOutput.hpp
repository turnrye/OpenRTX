/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_BASEBAND_OUTPUT_H
#define MODEM_BASEBAND_OUTPUT_H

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
 * The way out of a modulator: baseband samples, a chunk at a time, to the
 * transmitter's modulation input. It holds the two chunks the output stream
 * plays in turn, the stream and its audio path. A modulator fills the chunk
 * that is not playing, then sends it.
 */
class BasebandOutput
{
public:
    /**
     * Function given every chunk sent, for a host to see the baseband.
     *
     * @param samples: the chunk.
     * @param count: number of samples in the chunk.
     * @param context: pointer given with the function.
     */
    using SampleSink = void (*)(const int16_t *samples, size_t count,
                                void *context);

    /**
     * Constructor.
     */
    BasebandOutput();

    /**
     * Destructor.
     */
    ~BasebandOutput();

    /**
     * Allocate the two chunks.
     *
     * @param chunkSamples: number of samples in a chunk.
     */
    void init(const size_t chunkSamples);

    /**
     * Interrupt an output in progress and free the chunks.
     */
    void terminate();

    /**
     * Open the audio path to the transmitter and start the output stream.
     *
     * @param sampleRate: sample rate of the baseband, in Hz.
     * @return true if the output runs.
     */
    bool start(const uint32_t sampleRate);

    /**
     * Get the chunk to fill next.
     *
     * @return the chunk, of the size given to init().
     */
    stream_sample_t *chunk()
    {
        return idleBuffer;
    }

    /**
     * Send the chunk just filled, and wait for it to start playing. The
     * stream takes the chunk when it is told of it, and a stream being
     * stopped ends with the chunk it is playing: a chunk is filled first,
     * then sent.
     */
    void send();

    /**
     * Let the chunk that is playing end, then stop the stream and close the
     * audio path.
     */
    void stop();

    /**
     * Tell whether the output runs.
     *
     * @return true between start() and stop().
     */
    bool running() const
    {
        return txRunning;
    }

    /**
     * Give every chunk sent to a function as well.
     *
     * @param sink: the function, or nullptr for none.
     * @param context: pointer handed to the function.
     */
    void setSampleSink(SampleSink sink, void *context);

private:
    std::unique_ptr<stream_sample_t[]> buffer; ///< The two chunks.
    stream_sample_t *idleBuffer;               ///< The chunk not playing.
    size_t chunkSamples;                       ///< Samples in a chunk.
    SampleSink sampleSink;                     ///< Function given the chunks.
    void *sinkContext;                         ///< Its context.
    streamId outStream;                        ///< Baseband output stream.
    pathId outPath;                            ///< Baseband output path.
    bool txRunning;                            ///< Output running.
};

} /* Modem */

#endif /* MODEM_BASEBAND_OUTPUT_H */
