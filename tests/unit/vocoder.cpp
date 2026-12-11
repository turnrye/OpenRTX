/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>

#include "core/vocoder.h"
#include "protocols/DSTAR/Constants.hpp"
#include "protocols/DSTAR/VoiceFrame.hpp"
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

#ifdef CONFIG_DSTAR_VOICE
using fields_t = std::array<uint16_t, DStar::VoiceFrame::FIELDS>;
using voice_t = std::array<uint8_t, DStar::VOICE_SIZE>;

/// FNV-1a of the PCM the D-STAR vocoder makes of dstarFrames(): it decodes
/// in fixed point, the same on every machine.
static constexpr uint32_t DSTAR_DIGEST = 0xDFDD8D3Cu;

/**
 * Frames of made-up speech whose fields walk through their ranges, with a
 * silence frame every tenth one: the frames dstar_signal sends without a
 * voice file.
 */
static std::vector<voice_t> dstarFrames()
{
    std::vector<voice_t> frames(FRAMES);
    for (size_t i = 0; i < FRAMES; i++) {
        if ((i % 10) == 9) {
            std::copy(DStar::SILENCE.begin(), DStar::SILENCE.end(),
                      frames[i].begin());
            continue;
        }

        const fields_t fields = {
            static_cast<uint16_t>(40 + (i % 40)),
            static_cast<uint16_t>(i % 16),
            static_cast<uint16_t>(32 + (i % 24)),
            static_cast<uint16_t>((i * 7) % 512),
            static_cast<uint16_t>((i * 3) % 128),
            static_cast<uint16_t>(i % 16),
            static_cast<uint16_t>((i + 5) % 16),
            static_cast<uint16_t>((i + 9) % 16),
            static_cast<uint16_t>((i * 2) % 16),
        };
        DStar::VoiceFrame::pack(fields, frames[i].data());
    }

    return frames;
}

/**
 * Peak of a frame decoded.
 */
static int32_t peak(const pcm_t &pcm)
{
    int32_t p = 0;
    for (const int16_t s : pcm)
        p = std::max(p, std::abs(static_cast<int32_t>(s)));

    return p;
}

TEST_CASE("D-STAR vocoder decodes and does not encode", "[vocoder][dstar]")
{
    REQUIRE(dstar_vocoder_ambe.encode == nullptr);
    REQUIRE(dstar_vocoder_ambe.frameBytes == DStar::VOICE_SIZE);
    REQUIRE(dstar_vocoder_ambe.pcmSamples == VOCODER_FRAME_SAMPLES);

    // Without an encoder the codec thread refuses to encode
    REQUIRE(vocoder_init(&dstar_vocoder_ambe) == 0);
    REQUIRE(vocoder_startEncode(1) == -ENOTSUP);
    vocoder_terminate();
}

TEST_CASE("D-STAR silence frames decode to silence", "[vocoder][dstar]")
{
    REQUIRE(dstar_vocoder_ambe.init() == 0);
    for (size_t i = 0; i < FRAMES; i++) {
        pcm_t pcm;
        REQUIRE(dstar_vocoder_ambe.decode(DStar::SILENCE.data(), pcm.data())
                == 0);
        REQUIRE(peak(pcm) < 64);
    }
    dstar_vocoder_ambe.terminate();
}

TEST_CASE("D-STAR tone frames are muted", "[vocoder][dstar]")
{
    // A tone frame is no speech: the mode plays it at gain 0
    const fields_t tone = { 126, 3, 20, 140, 70, 5, 1, 2, 4 };
    voice_t frame;
    DStar::VoiceFrame::pack(tone, frame.data());

    DStar::VoiceFrame voice;
    REQUIRE(voice.unpack(frame.data()) == DStar::VoiceFrame::Kind::TONE);
    REQUIRE(voice.muted());
    REQUIRE(voice.unpack(DStar::SILENCE.data())
            == DStar::VoiceFrame::Kind::SILENCE);
    REQUIRE(voice.muted());

    const auto frames = dstarFrames();
    REQUIRE(voice.unpack(frames[0].data()) == DStar::VoiceFrame::Kind::SPEECH);
    REQUIRE(voice.muted() == false);
}

TEST_CASE("D-STAR vocoder output is stable", "[vocoder][dstar]")
{
    const auto frames = dstarFrames();

    REQUIRE(dstar_vocoder_ambe.init() == 0);
    uint32_t hash = FNV_OFFSET;
    int32_t loudest = 0;
    for (const auto &f : frames) {
        pcm_t pcm;
        REQUIRE(dstar_vocoder_ambe.decode(f.data(), pcm.data()) == 0);
        hash = digest(hash, pcm.data(), pcm.size());
        loudest = std::max(loudest, peak(pcm));
    }
    dstar_vocoder_ambe.terminate();

    REQUIRE(loudest > 1000);
    REQUIRE(hash == DSTAR_DIGEST);
}
#endif
