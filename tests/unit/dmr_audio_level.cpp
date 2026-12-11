/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The level DMR's capture hands the AMBE encoder on a radio with the mic AGC:
 * the AGC's speech level, which codec2 and IMBE get, lowered by the DMR
 * encode level, and peaks held under DMR's own limiter. The microphone plays
 * a scripted talker through fakes of the audio paths and streams, and the
 * fake encoder keeps every frame it is given.
 */

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

extern "C" {
#include "core/dmr_audio.h"
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/mic_frame.h"
#include "interfaces/dmr_codec.h"
}

using Catch::Matchers::WithinAbs;

using Frame = std::array<int16_t, DMR_CODEC_PCM_SAMPLES>;

static constexpr float FS = 8000.0f;
static constexpr float PI = 3.14159265f;
// Frames of a word and of the gap after it: 300 ms and 200 ms
static constexpr size_t WORD_FRAMES = 15;
static constexpr size_t GAP_FRAMES = 10;
// Frames at the start of a word left out of its level, while the gain ramps
static constexpr size_t RAMP_FRAMES = 3;
// DMR's limiter ceiling and knee at the encoder, dBFS: -3 and -12 dBFS at
// the AGC's level, lowered by the DMR encode level
static constexpr float DMR_CEILING_DB = -13.0f;
static constexpr float DMR_KNEE_DB = -22.0f;
// The AGC's own ceiling, dBFS, and the rounding of it to a sample
static constexpr float AGC_CEILING_DB = -1.0f;
static constexpr float ROUNDING_DB = 0.01f;

/* ---------------------------------------------------------------- the fakes */

static std::mutex fakeMutex;
static std::vector<Frame> script;  // What the microphone plays
static size_t scriptPos;
static std::vector<Frame> encoded; // What the encoder was given
static stream_sample_t inBuf[DMR_CODEC_PCM_SAMPLES];
static stream_sample_t outBuf[DMR_CODEC_PCM_SAMPLES];

extern "C" {

pathId audioPath_request(enum AudioSource source, enum AudioSink sink,
                         enum AudioPriority prio)
{
    (void)source;
    (void)sink;
    (void)prio;
    return 1;
}

enum PathStatus audioPath_getStatus(const pathId id)
{
    (void)id;
    return PATH_OPEN;
}

void audioPath_release(const pathId id)
{
    (void)id;
}

streamId audioStream_start(const pathId path, stream_sample_t *const buf,
                           const size_t length, const uint32_t sampleRate,
                           const uint8_t mode)
{
    (void)path;
    (void)buf;
    (void)length;
    (void)sampleRate;
    (void)mode;
    return 1;
}

void audioStream_stop(const streamId id)
{
    (void)id;
}

void audioStream_terminate(const streamId id)
{
    (void)id;
}

stream_sample_t *outputStream_getIdleBuffer(const streamId id)
{
    (void)id;
    return outBuf;
}

bool outputStream_sync(const streamId id, const bool bufChanged)
{
    (void)id;
    (void)bufChanged;
    return true;
}

/* The script's next frame, then the end of the stream. */
dataBlock_t inputStream_getData(streamId id)
{
    (void)id;
    std::lock_guard<std::mutex> lk(fakeMutex);
    if (scriptPos >= script.size()) {
        dataBlock_t end = { NULL, 0 };
        return end;
    }

    memcpy(inBuf, script[scriptPos].data(), sizeof(inBuf));
    scriptPos++;
    dataBlock_t block = { inBuf, DMR_CODEC_PCM_SAMPLES };
    return block;
}

bool dmr_codec_available(void)
{
    return true;
}

bool dmr_codec_init(void)
{
    return true;
}

void dmr_codec_decode(int16_t pcm[DMR_CODEC_PCM_SAMPLES],
                      const uint8_t frame[DMR_CODEC_FRAME_BYTES])
{
    (void)frame;
    memset(pcm, 0, DMR_CODEC_PCM_SAMPLES * sizeof(int16_t));
}

void dmr_codec_encode(uint8_t frame[DMR_CODEC_FRAME_BYTES],
                      const int16_t pcm[DMR_CODEC_PCM_SAMPLES])
{
    memset(frame, 0, DMR_CODEC_FRAME_BYTES);
    Frame f;
    memcpy(f.data(), pcm, sizeof(Frame));
    std::lock_guard<std::mutex> lk(fakeMutex);
    encoded.push_back(f);
}

} // extern "C"

/* ---------------------------------------------------------------- scenarios */

/**
 * Level of a frame.
 *
 * @param f: frame.
 * @return RMS level, dBFS.
 */
static float rmsDb(const Frame &f)
{
    double p = 0.0;
    for (int16_t s : f) {
        const double v = (double)s / 32768.0;
        p += v * v;
    }
    return (float)(10.0 * std::log10((p / (double)f.size()) + 1e-12));
}

/**
 * Largest magnitude in some frames.
 *
 * @param frames: frames.
 * @return the peak, dBFS.
 */
static float peakDb(const std::vector<Frame> &frames)
{
    int32_t peak = 0;
    for (const Frame &f : frames)
        for (int16_t s : f)
            peak = std::max<int32_t>(peak, std::abs((int32_t)s));
    return 20.0f * std::log10(((float)peak / 32768.0f) + 1e-9f);
}

/**
 * Write a talker: words of a 440 Hz sine, gaps of quiet noise.
 *
 * @param levelDb: word level at the microphone, dBFS RMS.
 * @param words: number of words.
 * @return the frames.
 */
static std::vector<Frame> talker(float levelDb, size_t words)
{
    const float amp = std::sqrt(2.0f) * 32768.0f
                    * std::pow(10.0f, levelDb / 20.0f);
    std::vector<Frame> out;
    uint32_t seed = 5;
    size_t phase = 0;
    for (size_t w = 0; w < words; w++) {
        for (size_t i = 0; i < WORD_FRAMES + GAP_FRAMES; i++) {
            Frame f;
            for (int16_t &s : f) {
                const float t = (float)(phase++) / FS;
                seed = (seed * 1664525u) + 1013904223u;
                float v = 3.0f * (((float)(seed >> 8) / 8388608.0f) - 1.0f);
                if (i < WORD_FRAMES)
                    v = amp * std::sin(2.0f * PI * 440.0f * t);
                s = (int16_t)std::lrint(
                    std::max(-32768.0f, std::min(32767.0f, v)));
            }
            out.push_back(f);
        }
    }
    return out;
}

/**
 * Level of the last word in a talker's frames, its ramp left out.
 *
 * @param frames: frames, as many as talker() wrote.
 * @return level, dBFS RMS.
 */
static float lastWordDb(const std::vector<Frame> &frames)
{
    const size_t start = frames.size() - GAP_FRAMES - WORD_FRAMES;
    double p = 0.0;
    for (size_t i = start + RAMP_FRAMES; i < start + WORD_FRAMES; i++)
        p += std::pow(10.0, rmsDb(frames[i]) / 10.0);
    return (float)(10.0 * std::log10(p / (WORD_FRAMES - RAMP_FRAMES)));
}

/**
 * Transmit a script on DMR.
 *
 * @param frames: what the microphone plays.
 * @return what the encoder was given, frame by frame.
 */
static std::vector<Frame> transmit(const std::vector<Frame> &frames)
{
    {
        std::lock_guard<std::mutex> lk(fakeMutex);
        script = frames;
        scriptPos = 0;
        encoded.clear();
    }

    REQUIRE(dmrAudio_startTx());
    for (int i = 0; (i < 10000) && dmrAudio_txRunning(); i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    REQUIRE_FALSE(dmrAudio_txRunning());
    dmrAudio_stopTx();

    std::lock_guard<std::mutex> lk(fakeMutex);
    REQUIRE(encoded.size() == frames.size());
    return encoded;
}

/**
 * Condition a script the way codec2 and IMBE get it, with the shared AGC.
 *
 * @param frames: what the microphone plays.
 * @return the conditioned frames.
 */
static std::vector<Frame> condition(std::vector<Frame> frames)
{
    struct micFrameState mic;
    REQUIRE(micFrame_init(&mic) == 0);
    for (Frame &f : frames)
        REQUIRE(micFrame_condition(&mic, f.data(), f.size()) == f.size());
    micFrame_terminate(&mic);
    return frames;
}

TEST_CASE("DMR encodes speech 10 dB under the other codecs, peaks limited",
          "[dmr][audio]")
{
    // A talker 12 dB under the AGC's target, 20 s to settle the AGC, then
    // the same talker on DMR and as codec2 and IMBE get it: the AGC's gain
    // carries from one transmission to the next
    const std::vector<Frame> words = talker(-30.0f, 40);
    transmit(words);
    const float dmr = lastWordDb(transmit(talker(-30.0f, 10)));
    const float other = lastWordDb(condition(talker(-30.0f, 10)));

    INFO("DMR " << dmr << " dBFS, codec2/IMBE " << other << " dBFS");
    REQUIRE_THAT(other, WithinAbs(-20.0f, 3.0f));
    REQUIRE_THAT(dmr - other, WithinAbs(-10.0f, 0.2f));

    // A sudden shout over full scale from the settled AGC: the AGC's
    // limiter holds the other codecs at -1 dBFS, DMR's holds it lower
    const std::vector<Frame> shout = talker(-3.0f, 2);
    const float dmrPeak = peakDb(transmit(shout));
    transmit(words);
    const float otherPeak = peakDb(condition(shout));

    INFO("DMR peak " << dmrPeak << " dBFS, codec2/IMBE " << otherPeak
                     << " dBFS");
    REQUIRE(dmrPeak <= DMR_CEILING_DB);
    REQUIRE(dmrPeak > DMR_KNEE_DB);
    REQUIRE(otherPeak <= AGC_CEILING_DB + ROUNDING_DB);
    REQUIRE(otherPeak > DMR_CEILING_DB);
}
