/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TETRAVOICE_H
#define TETRAVOICE_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <openacelp.h>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

/**
 * Speech for the test signals: 8 kHz audio, encoded to ACELP frames of
 * TETRA one after the other, from the start again once it is all sent.
 *
 * The audio is a voice made here, vowels on a gliding pitch with pauses
 * between them, or a file of 16 bit mono samples at 8 kHz, raw or WAV.
 */
class TetraVoice
{
public:
    static constexpr size_t FRAME_SAMPLES = OA_FRAME_SAMPLES; ///< 30 ms.
    static constexpr size_t FRAME_BITS = OA_FRAME_BITS;       ///< Per frame.
    static constexpr uint32_t SAMPLE_RATE = 8000;             ///< Of audio.

    /**
     * Constructor: the voice made here.
     */
    TetraVoice();

    /**
     * Destructor.
     */
    ~TetraVoice();

    /**
     * Take the audio from a file in place of the voice made here.
     *
     * @param path: 16 bit mono samples at 8 kHz, raw or WAV.
     * @return 0 on success, -EIO if the file cannot be read, -EINVAL if
     * it is a WAV of another format or holds less than a frame.
     */
    int load(const char *path);

    /**
     * Encode the next frame of the audio.
     *
     * @param bits: the frame, one bit per element.
     */
    void encode(uint8_t bits[FRAME_BITS]);

    /**
     * @return the audio, whole frames of it.
     */
    const std::vector<int16_t> &samples() const
    {
        return audio;
    }

private:
    /**
     * Make the voice.
     */
    void synthesize();

    /**
     * Read the samples of a WAV file after its header.
     *
     * @param file: the file, read up to its first chunk.
     * @param samples: the samples read.
     * @return 0 on success, -EINVAL if it is not 16 bit mono at 8 kHz.
     */
    int readWav(FILE *file, std::vector<int16_t> &samples);

    std::unique_ptr<oa_enc_t> encoder; ///< Its state is too large to copy.
    std::vector<int16_t> audio;        ///< Whole frames.
    size_t position;                   ///< Sample of the next frame.
};

#endif // TETRAVOICE_H
