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

using namespace DStar;

using fields_t = std::array<uint16_t, VoiceFrame::FIELDS>;

/// The fields of the silence frame (JARL 6.6), as RadioFoundry's
/// docs/spec/mbe-2400.md gives them.
static constexpr fields_t SILENCE_FIELDS = { 124, 0, 4, 165, 41, 10, 7, 7, 10 };

/// A tone frame: b0 126, the tone's index and volume in the other fields.
static constexpr fields_t TONE_FIELDS = { 126, 3, 20, 140, 70, 5, 1, 2, 4 };

/// A frame of speech.
static constexpr fields_t SPEECH_FIELDS = { 61, 9, 33, 300, 77, 6, 12, 3, 14 };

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
