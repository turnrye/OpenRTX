/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>

#include "core/vocoder.h"
#include "protocols/P25/modem/Vocoder.hpp"

/// Frames of the synthetic speech: two seconds.
static constexpr size_t FRAMES = 100;

/// Sample rate of the speech.
static constexpr double SAMPLE_RATE = 8000.0;

/// Offset basis of the FNV-1a hash.
static constexpr uint32_t FNV_OFFSET = 2166136261u;

using pcm_t = std::array<int16_t, VOCODER_FRAME_SAMPLES>;

/**
 * FNV-1a hash of a run of samples, chained from a previous hash.
 */
static uint32_t digest(uint32_t hash, const int16_t *pcm, const size_t count)
{
    for (size_t i = 0; i < count; i++) {
        const uint16_t s = static_cast<uint16_t>(pcm[i]);
        hash = (hash ^ (s & 0xFFu)) * 16777619u;
        hash = (hash ^ (s >> 8)) * 16777619u;
    }

    return hash;
}

/**
 * A frame of a voiced sound: a gliding pitch with three formant-like
 * partials, the same on every run.
 */
static void voicedFrame(const size_t index, pcm_t &pcm)
{
    for (size_t i = 0; i < pcm.size(); i++) {
        const double t = ((index * pcm.size()) + i) / SAMPLE_RATE;
        const double f0 = 120.0 + (40.0 * std::sin(2.0 * M_PI * 0.5 * t));
        double v = 0.0;
        for (int h = 1; h <= 3; h++)
            v += std::sin(2.0 * M_PI * f0 * h * t) / h;
        pcm[i] = static_cast<int16_t>(6000.0 * v);
    }
}

TEST_CASE("IMBE through the vocoder interface plays as the IMBE vocoder",
          "[vocoder][p25]")
{
    // Frames of the synthetic speech, coded once
    P25::Vocoder coder;
    coder.init();
    std::vector<std::array<uint8_t, P25::Vocoder::FRAME_BYTES>> frames(FRAMES);
    for (size_t i = 0; i < FRAMES; i++) {
        pcm_t pcm;
        voicedFrame(i, pcm);
        coder.encode(pcm.data(), frames[i].data());
    }

    // The IMBE synthesis draws from a pseudo-random generator global to the
    // library: both decodes start from the same draw, each in a process of
    // its own. The child decodes with the vocoder directly, as the P25 codec
    // thread did; the parent through the provider the codec thread runs.
    int fds[2];
    REQUIRE(pipe(fds) == 0);
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        P25::Vocoder direct;
        direct.init();
        uint32_t hash = FNV_OFFSET;
        for (const auto &f : frames) {
            pcm_t pcm;
            direct.decode(f.data(), pcm.data());
            hash = digest(hash, pcm.data(), pcm.size());
        }
        const ssize_t n = write(fds[1], &hash, sizeof(hash));
        _exit(n == sizeof(hash) ? 0 : 1);
    }

    REQUIRE(P25::imbe_ops.frameBytes == P25::Vocoder::FRAME_BYTES);
    REQUIRE(P25::imbe_ops.pcmSamples == VOCODER_FRAME_SAMPLES);
    REQUIRE(P25::imbe_ops.init() == 0);
    uint32_t hash = FNV_OFFSET;
    int32_t peak = 0;
    for (const auto &f : frames) {
        pcm_t pcm;
        REQUIRE(P25::imbe_ops.decode(f.data(), pcm.data()) == 0);
        hash = digest(hash, pcm.data(), pcm.size());
        for (const int16_t s : pcm)
            peak = std::max(peak, std::abs(static_cast<int32_t>(s)));
    }
    P25::imbe_ops.terminate();

    uint32_t expected = 0;
    REQUIRE(read(fds[0], &expected, sizeof(expected)) == sizeof(expected));
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    REQUIRE(WIFEXITED(status));
    REQUIRE(WEXITSTATUS(status) == 0);
    close(fds[0]);
    close(fds[1]);

    // Speech, not silence, and the same speech
    REQUIRE(peak > 1000);
    REQUIRE(hash == expected);
}
