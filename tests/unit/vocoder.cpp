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
#include "protocols/DSTAR/FrameDecoder.hpp"
#include "protocols/DSTAR/FrameEncoder.hpp"
#include "protocols/DSTAR/SlowDataEncoder.hpp"
#include "protocols/DSTAR/VoiceFrame.hpp"
#include "protocols/DSTAR/VoiceGate.hpp"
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

TEST_CASE("D-STAR vocoder encodes only with voice transmit", "[vocoder][dstar]")
{
    REQUIRE(dstar_vocoder_ambe.frameBytes == DStar::VOICE_SIZE);
    REQUIRE(dstar_vocoder_ambe.pcmSamples == VOCODER_FRAME_SAMPLES);
#ifdef CONFIG_DSTAR_VOICE_TX
    REQUIRE(dstar_vocoder_ambe.encode != nullptr);
#else
    // Without an encoder the codec thread refuses to encode
    REQUIRE(dstar_vocoder_ambe.encode == nullptr);
    REQUIRE(vocoder_init(&dstar_vocoder_ambe) == 0);
    REQUIRE(vocoder_startEncode(1) == -ENOTSUP);
    vocoder_terminate();
#endif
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

/// Frames of noise after a signal cut in the gated decode tests.
static constexpr size_t CUT_FRAMES = 150;

/// Peak of a frame the decoder mutes: its comfort noise.
static constexpr int32_t MUTED_PEAK = 8;

/// Frames the decoder repeats the last frame played before it mutes.
static constexpr size_t REPEATED_FRAMES = 3;

/**
 * xorshift32: the same random bits on every run.
 */
static uint32_t nextRandom(uint32_t &state)
{
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

/**
 * Decode a frame as the D-STAR mode does, through the voice gate: the peak
 * of the PCM played, 0 for nothing played.
 */
static int32_t gatedPeak(DStar::VoiceGate &gate, const voice_t &frame)
{
    DStar::VoiceFrame voice;
    voice.unpack(frame.data());

    voice_t lost;
    const uint8_t *field = frame.data();
    switch (gate.update(voice.bitErrors())) {
        case DStar::VoiceGate::Action::PLAY:
            break;

        case DStar::VoiceGate::Action::CONCEAL:
            DStar::VoiceFrame::packLost(lost.data());
            field = lost.data();
            break;

        case DStar::VoiceGate::Action::STOP:
            return 0;
    }

    pcm_t pcm;
    REQUIRE(dstar_vocoder_ambe.decode(field, pcm.data()) == 0);
    return peak(pcm);
}

TEST_CASE("D-STAR voice cut without an end plays no noise", "[vocoder][dstar]")
{
    const auto frames = dstarFrames();
    uint32_t state = 0x0BADC0DEu;

    REQUIRE(dstar_vocoder_ambe.init() == 0);
    DStar::VoiceGate gate;
    int32_t loudest = 0;
    for (size_t i = 0; i < (frames.size() - 1); i++)
        loudest = std::max(loudest, gatedPeak(gate, frames[i]));
    REQUIRE(loudest > 1000);

    // Discriminator noise, no end pattern: the last speech repeated, then
    // the decoder's mute, then nothing
    for (size_t i = 0; i < CUT_FRAMES; i++) {
        voice_t noise;
        for (uint8_t &byte : noise)
            byte = static_cast<uint8_t>(nextRandom(state));

        const int32_t p = gatedPeak(gate, noise);
        if (i >= REPEATED_FRAMES)
            REQUIRE(p <= MUTED_PEAK);
    }
    dstar_vocoder_ambe.terminate();

    // The same noise decoded as it comes is played loud
    state = 0x0BADC0DEu;
    REQUIRE(dstar_vocoder_ambe.init() == 0);
    loudest = 0;
    for (size_t i = 0; i < CUT_FRAMES; i++) {
        voice_t noise;
        for (uint8_t &byte : noise)
            byte = static_cast<uint8_t>(nextRandom(state));

        pcm_t pcm;
        REQUIRE(dstar_vocoder_ambe.decode(noise.data(), pcm.data()) == 0);
        loudest = std::max(loudest, peak(pcm));
    }
    dstar_vocoder_ambe.terminate();
    REQUIRE(loudest > 1000);
}

TEST_CASE("D-STAR voice back within the hold plays again", "[vocoder][dstar]")
{
    const auto frames = dstarFrames();
    uint32_t state = 0x600DF00Du;

    REQUIRE(dstar_vocoder_ambe.init() == 0);
    DStar::VoiceGate gate;
    for (size_t i = 0; i < 40; i++)
        gatedPeak(gate, frames[i]);

    // A fade shorter than the hold: concealed, then the speech again
    for (size_t i = 0; i < 5; i++) {
        voice_t noise;
        for (uint8_t &byte : noise)
            byte = static_cast<uint8_t>(nextRandom(state));
        gatedPeak(gate, noise);
    }

    int32_t loudest = 0;
    for (size_t i = 40; i < 48; i++)
        loudest = std::max(loudest, gatedPeak(gate, frames[i]));
    dstar_vocoder_ambe.terminate();

    REQUIRE(loudest > 1000);
}

/// Peak of a frame the decoder makes from nothing heard: quiet.
static constexpr int32_t QUIET_PEAK = 64;

/// Peak of a frame played at speech level.
static constexpr int32_t LOUD_PEAK = 1000;

TEST_CASE("D-STAR decoder repeats nothing of a stream before a reset",
          "[vocoder][dstar]")
{
    const auto frames = dstarFrames();
    voice_t lost;
    DStar::VoiceFrame::packLost(lost.data());
    pcm_t pcm;

    // A lost frame repeats the speech before it
    REQUIRE(dstar_vocoder_ambe.init() == 0);
    for (size_t i = 0; i < 8; i++)
        dstar_vocoder_ambe.decode(frames[i].data(), pcm.data());
    dstar_vocoder_ambe.decode(lost.data(), pcm.data());
    REQUIRE(peak(pcm) > LOUD_PEAK);

    // Not across a reset, which the codec thread does on each new stream
    REQUIRE(dstar_vocoder_ambe.reset != nullptr);
    for (size_t i = 0; i < 8; i++)
        dstar_vocoder_ambe.decode(frames[i].data(), pcm.data());
    dstar_vocoder_ambe.reset();
    for (size_t i = 0; i < (REPEATED_FRAMES + 1); i++) {
        dstar_vocoder_ambe.decode(lost.data(), pcm.data());
        REQUIRE(peak(pcm) < QUIET_PEAK);
    }
    dstar_vocoder_ambe.terminate();
}

/// Frames before the cut in the receive chain test: two superframes, then
/// the cut at a position of the third.
static constexpr size_t CUT_LEAD = 2 * DStar::SUPERFRAME_FRAMES;

/// Step between the positions of the cut in a superframe.
static constexpr size_t CUT_STEP = 4;

/// Frames after the cut the fast data flag is held up for, at most: each
/// count up to it is tried, past the hold and two superframes.
static constexpr size_t MAX_FLAGGED = 45;

/// Noise draws for each cut.
static constexpr size_t CUT_DRAWS = 1;

/// Mini-header of a fast data block of 20 bytes (JARL chapter 7).
static constexpr uint8_t FAST_MINI_HEADER = 0x94;

/**
 * The receive chain of the D-STAR mode, as OpMode_DSTAR::receiveFrame() and
 * playVoice() run it: the frame decoder, the voice gate on every frame, the
 * codec reset when the voice starts after a stop. skipFastData reproduces
 * the v0.5.0-920 mode instead, which did not show the gate the frames
 * flagged as fast data.
 */
class ReceiveChain
{
public:
    explicit ReceiveChain(const bool skipFastData) :
        skipFastData(skipFastData), stopped(true)
    {
    }

    /**
     * Receive a frame.
     *
     * @param frame: the frame.
     * @param flagged: hold the fast data flag up, whatever the decoder says.
     * @return the peak of the PCM played, 0 for nothing played.
     */
    int32_t receive(const DStar::frame_t &frame, const bool flagged)
    {
        decoder.decodeFrame(frame);
        if (skipFastData && (flagged || decoder.fastData()))
            return 0;

        const DStar::VoiceFrame &voice = decoder.voice();
        voice_t lost;
        const uint8_t *field = frame.data();
        bool muted = voice.muted();
        switch (gate.update(voice.bitErrors())) {
            case DStar::VoiceGate::Action::PLAY:
                break;

            case DStar::VoiceGate::Action::CONCEAL:
                DStar::VoiceFrame::packLost(lost.data());
                field = lost.data();
                muted = false;
                break;

            case DStar::VoiceGate::Action::STOP:
                stopped = true;
                return 0;
        }

        if (stopped)
            dstar_vocoder_ambe.reset();
        stopped = false;

        pcm_t pcm;
        REQUIRE(dstar_vocoder_ambe.decode(field, pcm.data()) == 0);
        return muted ? 0 : peak(pcm);
    }

private:
    DStar::FrameDecoder decoder;
    DStar::VoiceGate gate;
    bool skipFastData;
    bool stopped;
};

/**
 * Cut a signal after CUT_LEAD + offset frames and receive CUT_FRAMES of
 * noise, no end pattern. The fast data flag is held up for the first
 * flaggedFrames of it, and the noise until the end of the next superframe
 * looks like fast data, data syncs and mini-headers, raising the decoder's
 * own flag after that.
 *
 * @return the loudest frame played after the decoder's repeats.
 */
static int32_t cutPeak(const bool skipFastData, const size_t offset,
                       const size_t flaggedFrames, uint32_t &state)
{
    const auto speech = dstarFrames();
    DStar::FrameEncoder enc;
    DStar::codedHeader_t coded;
    DStar::Header header;
    header.updateCrc();
    enc.setMessage("cut");
    enc.encodeHeader(header, coded);

    REQUIRE(dstar_vocoder_ambe.init() == 0);
    ReceiveChain chain(skipFastData);
    const size_t lead = CUT_LEAD + offset;
    for (size_t i = 0; i < lead; i++) {
        DStar::frame_t f;
        enc.encodeFrame(speech[i % speech.size()].data(), f);
        chain.receive(f, false);
    }

    // The superframe after the cut's is fast data, which the data sync of
    // the one after it ends
    const size_t lastFast = (lead / DStar::SUPERFRAME_FRAMES) + 1;
    int32_t loudest = 0;
    for (size_t i = 0; i < CUT_FRAMES; i++) {
        DStar::frame_t f;
        for (uint8_t &byte : f)
            byte = static_cast<uint8_t>(nextRandom(state));

        const size_t pos = (lead + i) % DStar::SUPERFRAME_FRAMES;
        const size_t sf = (lead + i) / DStar::SUPERFRAME_FRAMES;
        if ((pos == 0) && (sf <= (lastFast + 1))) {
            std::copy(DStar::DATA_SYNC.begin(), DStar::DATA_SYNC.end(),
                      &f[DStar::VOICE_SIZE]);
        } else if (((pos % 2) == 1) && (sf <= lastFast)) {
            f[DStar::VOICE_SIZE] = FAST_MINI_HEADER
                                 ^ DStar::SLOW_DATA_SCRAMBLER[0];
        }

        const int32_t p = chain.receive(f, i < flaggedFrames);
        if (i >= REPEATED_FRAMES)
            loudest = std::max(loudest, p);
    }

    dstar_vocoder_ambe.terminate();
    return loudest;
}

TEST_CASE("D-STAR fast data flagged on noise after a cut plays nothing late",
          "[vocoder][dstar]")
{
    uint32_t state = 0xFA57DA7Au;
    size_t bursts920 = 0;

    for (size_t offset = 0; offset < DStar::SUPERFRAME_FRAMES;
         offset += CUT_STEP) {
        for (size_t flagged = 1; flagged <= MAX_FLAGGED; flagged++) {
            for (size_t draw = 0; draw < CUT_DRAWS; draw++) {
                uint32_t again = state;
                REQUIRE(cutPeak(false, offset, flagged, state) <= MUTED_PEAK);

                // The same noise through the v0.5.0-920 chain
                if (cutPeak(true, offset, flagged, again) > LOUD_PEAK)
                    bursts920++;
            }
        }
    }

    // The test sees the burst the v0.5.0-920 chain played
    REQUIRE(bursts920 > 0);
}

#ifdef CONFIG_DSTAR_VOICE_TX
/// Frames the encoder and decoder take to settle, left out of the measures.
static constexpr size_t SETTLE_FRAMES = 10;

/// Shortest and longest pitch period looked for, in samples: 400 and 50 Hz.
static constexpr size_t MIN_LAG = 20;
static constexpr size_t MAX_LAG = 160;

/// Root mean square of quiet output.
static constexpr double QUIET_RMS = 100.0;

/**
 * Root mean square of a run of samples.
 */
static double rms(const std::vector<int16_t> &pcm)
{
    double sum = 0.0;
    for (const int16_t s : pcm)
        sum += static_cast<double>(s) * s;

    return std::sqrt(sum / pcm.size());
}

/// Samples of each window the periodicity is measured on: 60 ms.
static constexpr size_t WINDOW = 3 * VOCODER_FRAME_SAMPLES;

/**
 * Strength of the periodicity of a run of samples: the mean, over windows
 * of WINDOW samples, of the highest normalised autocorrelation over the
 * pitch lags; near 1 for voiced speech and near 0 for noise.
 */
static double periodicity(const std::vector<int16_t> &pcm)
{
    double total = 0.0;
    size_t windows = 0;

    for (size_t start = 0; (start + WINDOW) <= pcm.size(); start += WINDOW) {
        const int16_t *w = &pcm[start];
        double energy = 0.0;
        for (size_t i = 0; i < WINDOW; i++)
            energy += static_cast<double>(w[i]) * w[i];

        double best = 0.0;
        for (size_t lag = MIN_LAG; lag <= MAX_LAG; lag++) {
            double sum = 0.0;
            for (size_t i = lag; i < WINDOW; i++)
                sum += static_cast<double>(w[i]) * w[i - lag];
            best = std::max(best, sum / energy);
        }

        total += best;
        windows += 1;
    }

    return total / windows;
}

/**
 * Encode frames of PCM with the D-STAR vocoder and decode them again: the
 * frames coded, and the PCM decoded after the first SETTLE_FRAMES.
 */
static std::vector<int16_t> roundTrip(const std::vector<pcm_t> &in,
                                      std::vector<voice_t> &coded)
{
    REQUIRE(dstar_vocoder_ambe.init() == 0);
    std::vector<int16_t> out;
    coded.resize(in.size());
    for (size_t i = 0; i < in.size(); i++) {
        pcm_t pcm = in[i];
        REQUIRE(dstar_vocoder_ambe.encode(pcm.data(), coded[i].data()) == 0);
        REQUIRE(dstar_vocoder_ambe.decode(coded[i].data(), pcm.data()) == 0);
        if (i >= SETTLE_FRAMES)
            out.insert(out.end(), pcm.begin(), pcm.end());
    }
    dstar_vocoder_ambe.terminate();

    return out;
}

TEST_CASE("D-STAR speech encoded and decoded is speech", "[vocoder][dstar]")
{
    std::vector<pcm_t> in(FRAMES);
    std::vector<int16_t> input;
    for (size_t i = 0; i < FRAMES; i++) {
        voicedFrame(i, in[i]);
        if (i >= SETTLE_FRAMES)
            input.insert(input.end(), in[i].begin(), in[i].end());
    }

    std::vector<voice_t> coded;
    const std::vector<int16_t> out = roundTrip(in, coded);

    // Every frame is clean speech on the air
    DStar::VoiceFrame voice;
    for (const voice_t &frame : coded) {
        REQUIRE(voice.unpack(frame.data()) == DStar::VoiceFrame::Kind::SPEECH);
        REQUIRE(voice.bitErrors() == 0);
    }

    // As loud as the input within 6 dB, and voiced: periodic at a pitch
    const double ratio = rms(out) / rms(input);
    REQUIRE(ratio > 0.5);
    REQUIRE(ratio < 2.0);
    REQUIRE(periodicity(input) > 0.5);
    REQUIRE(periodicity(out) > 0.5);
}

TEST_CASE("D-STAR silence encoded and decoded is quiet", "[vocoder][dstar]")
{
    std::vector<pcm_t> in(FRAMES);
    for (pcm_t &pcm : in)
        pcm.fill(0);

    std::vector<voice_t> coded;
    const std::vector<int16_t> out = roundTrip(in, coded);

    REQUIRE(rms(out) < QUIET_RMS);
}
#endif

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

TEST_CASE("A codec the target does not name has no provider, and runs mute",
          "[vocoder]")
{
    // The emulator names IMBE and D-STAR's AMBE, not DMR's AMBE+2
    REQUIRE(vocoder_provider(VOCODER_IMBE) == &P25::imbe_ops);
    REQUIRE(vocoder_provider(VOCODER_AMBE_DSTAR) == &dstar_vocoder_ambe);
    REQUIRE(vocoder_provider(VOCODER_AMBE2) == nullptr);

    REQUIRE(vocoder_init(vocoder_provider(VOCODER_AMBE2)) == -ENOTSUP);
    REQUIRE(vocoder_startDecode(0) == -ENOTSUP);
    REQUIRE(vocoder_startEncode(0) == -ENOTSUP);
    REQUIRE(vocoder_running() == false);

    const uint8_t frame[VOCODER_MAX_FRAME_BYTES] = {};
    uint8_t out[VOCODER_MAX_FRAME_BYTES];
    REQUIRE(vocoder_pushFrame(frame, false, 100) == -EPERM);
    REQUIRE(vocoder_popFrame(out, false) == -EPERM);
    vocoder_terminate();
}

/**
 * A codec that plays and records by itself: it counts what the codec thread
 * hands it, and records the frames it is given to record.
 */
static struct {
    std::vector<std::array<uint8_t, 9>> played;
    std::vector<std::array<uint8_t, 9>> toRecord;
    int startRet = 0;
    int starts = 0;
    int stops = 0;
    bool lastEncode = false;
    int sampleCalls = 0;
} routed;

static int routedInit(void)
{
    return 0;
}

static void routedTerminate(void)
{
}

static int routedEncode(const int16_t *pcm, uint8_t *frame)
{
    (void)pcm;
    (void)frame;
    routed.sampleCalls++;
    return 0;
}

static int routedDecode(const uint8_t *frame, int16_t *pcm)
{
    (void)frame;
    (void)pcm;
    routed.sampleCalls++;
    return 0;
}

static int routedStart(pathId path, bool encode)
{
    (void)path;
    routed.starts++;
    routed.lastEncode = encode;
    return routed.startRet;
}

static int routedPlay(const uint8_t *frame, uint8_t gainPercent)
{
    (void)gainPercent;
    std::array<uint8_t, 9> f;
    std::copy(frame, frame + 9, f.begin());
    routed.played.push_back(f);
    return 0;
}

static int routedRecord(uint8_t *frame)
{
    if (routed.toRecord.empty())
        return -EAGAIN;
    std::copy(routed.toRecord.front().begin(), routed.toRecord.front().end(),
              frame);
    routed.toRecord.erase(routed.toRecord.begin());
    return 0;
}

static void routedStop(void)
{
    routed.stops++;
}

static struct vocoder_ops makeRoutedOps()
{
    struct vocoder_ops ops = {};
    ops.name = "routed";
    ops.init = routedInit;
    ops.terminate = routedTerminate;
    ops.encode = routedEncode;
    ops.decode = routedDecode;
    ops.frameBytes = 9;
    ops.pcmSamples = VOCODER_FRAME_SAMPLES;
    ops.routeStart = routedStart;
    ops.routePlay = routedPlay;
    ops.routeRecord = routedRecord;
    ops.routeStop = routedStop;
    return ops;
}

static const struct vocoder_ops routedOps = makeRoutedOps();

template <typename F>
static bool within2s(F done)
{
    for (int i = 0; i < 2000; i++) {
        if (done())
            return true;
        usleep(1000);
    }
    return false;
}

TEST_CASE("A codec that plays and records by itself gets the frames",
          "[vocoder]")
{
    routed = {};
    REQUIRE(vocoder_init(&routedOps) == 0);

    // Playing: the frames in their order, no stream, no decode()
    pathId spk = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    REQUIRE(spk > 0);
    REQUIRE(vocoder_startDecode(spk) == 0);
    for (uint8_t k = 0; k < 3; k++) {
        const uint8_t frame[VOCODER_MAX_FRAME_BYTES] = { k, 1, 2, 3, 4,
                                                         5, 6, 7, k };
        REQUIRE(vocoder_pushFrame(frame, true, 100) == 0);
    }
    REQUIRE(within2s([] { return routed.played.size() == 3; }));
    REQUIRE(routed.starts == 1);
    REQUIRE(routed.lastEncode == false);
    for (uint8_t k = 0; k < 3; k++) {
        REQUIRE(routed.played[k][0] == k);
        REQUIRE(routed.played[k][8] == k);
    }
    vocoder_stop(spk);
    REQUIRE(routed.stops == 1);
    REQUIRE(vocoder_running() == false);
    audioPath_release(spk);

    // Recording: the codec's frames come out of the queue
    routed.toRecord = { { 9, 8, 7, 6, 5, 4, 3, 2, 1 },
                        { 1, 2, 3, 4, 5, 6, 7, 8, 9 } };
    pathId mic = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
    REQUIRE(mic > 0);
    REQUIRE(vocoder_startEncode(mic) == 0);
    uint8_t out[VOCODER_MAX_FRAME_BYTES];
    REQUIRE(vocoder_popFrame(out, true) == 0);
    REQUIRE(out[0] == 9);
    REQUIRE(vocoder_popFrame(out, true) == 0);
    REQUIRE(out[0] == 1);
    REQUIRE(routed.lastEncode == true);
    vocoder_stop(mic);
    REQUIRE(routed.stops == 2);
    audioPath_release(mic);

    // Closing the path ends the route too
    spk = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    REQUIRE(vocoder_startDecode(spk) == 0);
    audioPath_release(spk);
    REQUIRE(within2s([] { return routed.stops == 3; }));

    REQUIRE(routed.sampleCalls == 0);
    vocoder_terminate();
}

TEST_CASE("A codec whose route fails ends the codec thread", "[vocoder]")
{
    routed = {};
    REQUIRE(vocoder_init(&routedOps) == 0);

    // Another error ends the thread: nothing runs, nothing is stopped
    routed.startRet = -EIO;
    pathId spk = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    REQUIRE(vocoder_startDecode(spk) == 0);
    REQUIRE(within2s([] { return vocoder_running() == false; }));
    REQUIRE(routed.starts == 1);
    REQUIRE(routed.stops == 0);
    audioPath_release(spk);
    vocoder_terminate();
}
