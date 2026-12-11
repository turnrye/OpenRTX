/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <cstring>

#include "protocols/DSTAR/Constants.hpp"
#include "protocols/DSTAR/VoiceFrame.hpp"
#include "protocols/DSTAR/VoiceGate.hpp"

using namespace DStar;

using fields_t = std::array<uint16_t, VoiceFrame::FIELDS>;

/// The fields of the silence frame (JARL 6.6), as RadioFoundry's
/// docs/spec/mbe-2400.md gives them.
static constexpr fields_t SILENCE_FIELDS = { 124, 0, 4, 165, 41, 10, 7, 7, 10 };

/// A tone frame: b0 126, the tone's index and volume in the other fields.
static constexpr fields_t TONE_FIELDS = { 126, 3, 20, 140, 70, 5, 1, 2, 4 };

/// A frame of speech.
static constexpr fields_t SPEECH_FIELDS = { 61, 9, 33, 300, 77, 6, 12, 3, 14 };

/// Noise frames tried: a minute of them.
static constexpr size_t NOISE_FRAMES = 3000;

using Action = VoiceGate::Action;
using voice_t = std::array<uint8_t, VOICE_SIZE>;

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
 * A frame cut out of discriminator noise: every bit random.
 */
static voice_t noiseFrame(uint32_t &state)
{
    voice_t frame;
    for (uint8_t &byte : frame)
        byte = static_cast<uint8_t>(nextRandom(state));

    return frame;
}

/**
 * A frame of speech through a channel flipping each bit with a probability.
 */
static voice_t weakFrame(uint32_t &state, const uint32_t perMillion)
{
    voice_t frame;
    VoiceFrame::pack(SPEECH_FIELDS, frame.data());
    for (size_t bit = 0; bit < (VOICE_SIZE * 8); bit++) {
        if ((nextRandom(state) % 1000000u) < perMillion)
            frame[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
    }

    return frame;
}

/**
 * Gate a frame as the mode does: by the bits its FEC corrected.
 */
static Action gate(VoiceGate &voiceGate, const voice_t &frame)
{
    VoiceFrame voice;
    voice.unpack(frame.data());
    return voiceGate.update(voice.bitErrors());
}

/**
 * Start a gate on a clean signal.
 */
static void startClean(VoiceGate &voiceGate)
{
    voice_t speech;
    VoiceFrame::pack(SPEECH_FIELDS, speech.data());

    // Stopped at first: two clean frames start the voice
    REQUIRE(gate(voiceGate, speech) == Action::STOP);
    REQUIRE(gate(voiceGate, speech) == Action::PLAY);
    REQUIRE(gate(voiceGate, speech) == Action::PLAY);
}

TEST_CASE("D-STAR silence frame decodes to its fields", "[dstar][voice]")
{
    VoiceFrame frame;

    REQUIRE(frame.unpack(SILENCE.data()) == VoiceFrame::Kind::SILENCE);
    REQUIRE(frame.fields() == SILENCE_FIELDS);
    REQUIRE(frame.bitErrors() == 0);

    std::array<uint8_t, VOICE_SIZE> packed;
    VoiceFrame::pack(SILENCE_FIELDS, packed.data());
    REQUIRE(memcmp(packed.data(), SILENCE.data(), VOICE_SIZE) == 0);
}

TEST_CASE("D-STAR voice frames are told apart by b0", "[dstar][voice]")
{
    VoiceFrame frame;
    std::array<uint8_t, VOICE_SIZE> packed;

    VoiceFrame::pack(SPEECH_FIELDS, packed.data());
    REQUIRE(frame.unpack(packed.data()) == VoiceFrame::Kind::SPEECH);
    REQUIRE(frame.fields() == SPEECH_FIELDS);

    VoiceFrame::pack(TONE_FIELDS, packed.data());
    REQUIRE(frame.unpack(packed.data()) == VoiceFrame::Kind::TONE);
    REQUIRE(frame.fields() == TONE_FIELDS);

    // b0 125 and 127 are lost frames
    fields_t lost = SPEECH_FIELDS;
    lost[0] = 125;
    VoiceFrame::pack(lost, packed.data());
    REQUIRE(frame.unpack(packed.data()) == VoiceFrame::Kind::BAD);
    lost[0] = 127;
    VoiceFrame::pack(lost, packed.data());
    REQUIRE(frame.unpack(packed.data()) == VoiceFrame::Kind::BAD);
}

TEST_CASE("D-STAR voice frame FEC corrects and counts errors", "[dstar][voice]")
{
    VoiceFrame frame;
    std::array<uint8_t, VOICE_SIZE> packed;
    VoiceFrame::pack(SPEECH_FIELDS, packed.data());

    // Every single bit error, wherever it falls: corrected in C0 and C1,
    // a changed field in C2
    for (size_t bit = 0; bit < (VOICE_SIZE * 8); bit++) {
        std::array<uint8_t, VOICE_SIZE> hit = packed;
        hit[bit / 8] ^= static_cast<uint8_t>(1u << (bit % 8));
        frame.unpack(hit.data());
        const bool same = (frame.fields() == SPEECH_FIELDS);
        if (same)
            REQUIRE(frame.bitErrors() == 1);
        else
            REQUIRE(frame.bitErrors() == 0);
    }

    // Four errors in C0 are past correction: a bad frame. The two most and
    // the two least significant bits of the first byte belong to C0.
    std::array<uint8_t, VOICE_SIZE> hit = packed;
    hit[0] ^= 0xC3;
    REQUIRE(frame.unpack(hit.data()) == VoiceFrame::Kind::BAD);
}

TEST_CASE("D-STAR lost voice field is past correction", "[dstar][voice]")
{
    voice_t lost;
    VoiceFrame::packLost(lost.data());

    VoiceFrame frame;
    REQUIRE(frame.unpack(lost.data()) == VoiceFrame::Kind::BAD);
}

TEST_CASE("D-STAR voice gate never plays noise after a signal is cut",
          "[dstar][voice]")
{
    uint32_t state = 0x12345678u;
    size_t decodable = 0;

    for (size_t cut = 0; cut < NOISE_FRAMES / 30; cut++) {
        VoiceGate voiceGate;
        startClean(voiceGate);

        // Thirty frames of noise, no end pattern: concealed for the hold,
        // then stopped, and never played
        for (size_t i = 0; i < 30; i++) {
            const voice_t noise = noiseFrame(state);
            VoiceFrame voice;
            if (voice.unpack(noise.data()) != VoiceFrame::Kind::BAD)
                decodable += 1;

            const Action action = voiceGate.update(voice.bitErrors());
            REQUIRE(action != Action::PLAY);
            if (i < VoiceGate::HOLD_FRAMES)
                REQUIRE(action == Action::CONCEAL);
            else
                REQUIRE(action == Action::STOP);
        }
    }

    // Without the gate, noise frames would mostly be played as speech
    REQUIRE(decodable > (NOISE_FRAMES / 4));
}

TEST_CASE("D-STAR voice gate never starts on noise", "[dstar][voice]")
{
    uint32_t state = 0x9E3779B9u;
    VoiceGate voiceGate;

    for (size_t i = 0; i < NOISE_FRAMES; i++)
        REQUIRE(gate(voiceGate, noiseFrame(state)) == Action::STOP);
}

TEST_CASE("D-STAR voice gate plays a weak signal through", "[dstar][voice]")
{
    // Bit error rates of 1 % and 2 %: the voice is never stopped, and
    // nearly every frame played; a frame concealed repeats the one before
    struct weakCase {
        uint32_t perMillion;
        size_t minPlayed;
    };
    static constexpr weakCase CASES[] = {
        { 10000, (NOISE_FRAMES * 97) / 100 },
        { 20000, (NOISE_FRAMES * 88) / 100 },
    };

    for (const weakCase &c : CASES) {
        uint32_t state = 0x2545F491u;
        VoiceGate voiceGate;
        startClean(voiceGate);

        size_t played = 0;
        for (size_t i = 0; i < NOISE_FRAMES; i++) {
            const voice_t frame = weakFrame(state, c.perMillion);
            const Action action = gate(voiceGate, frame);
            REQUIRE(action != Action::STOP);
            if (action == Action::PLAY)
                played += 1;
        }

        REQUIRE(played >= c.minPlayed);
    }
}

TEST_CASE("D-STAR voice gate resumes a signal back within the hold",
          "[dstar][voice]")
{
    uint32_t state = 0xCAFEF00Du;
    voice_t speech;
    VoiceFrame::pack(SPEECH_FIELDS, speech.data());

    // Back within the hold: its first clean frame plays
    VoiceGate voiceGate;
    startClean(voiceGate);
    for (size_t i = 0; i < (VoiceGate::HOLD_FRAMES - 1); i++)
        REQUIRE(gate(voiceGate, noiseFrame(state)) == Action::CONCEAL);
    REQUIRE(gate(voiceGate, speech) == Action::PLAY);
    REQUIRE(gate(voiceGate, speech) == Action::PLAY);

    // Back after the hold: the voice starts again on two clean frames
    for (size_t i = 0; i < VoiceGate::HOLD_FRAMES; i++)
        REQUIRE(gate(voiceGate, noiseFrame(state)) == Action::CONCEAL);
    REQUIRE(gate(voiceGate, noiseFrame(state)) == Action::STOP);
    REQUIRE(gate(voiceGate, speech) == Action::STOP);
    REQUIRE(gate(voiceGate, speech) == Action::PLAY);
}
