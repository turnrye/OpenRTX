/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <cstring>

#include "platform/targets/ID5100_main/dsp_m17.h"
#include "platform/targets/ID5100_main/dsp_proto.h"
#include "platform/targets/ID5100_main/voice_link.h"

TEST_CASE("ID-5100 voice link: prompt frames to the main", "[id5100][voice]")
{
    uint8_t msg[VOICE_LINK_MAX];
    const uint8_t frames[16] = { 1, 2,  3,  4,  5,  6,  7,  8,
                                 9, 10, 11, 12, 13, 14, 15, 16 };
    uint8_t cmd = 0, seq = 0;

    size_t len = voiceLink_build(msg, VOICE_LINK_DATA, 7, frames, 2);
    REQUIRE(len == 18);
    REQUIRE(voiceLink_parse(msg, len, &cmd, &seq) == 2);
    CHECK(cmd == VOICE_LINK_DATA);
    CHECK(seq == 7);
    CHECK(std::memcmp(&msg[VOICE_LINK_HDR], frames, 16) == 0);

    // Too many frames for a message
    CHECK(voiceLink_build(msg, VOICE_LINK_DATA, 0, frames, 3) == 0);

    // START and END carry none
    len = voiceLink_build(msg, VOICE_LINK_START, 0, nullptr, 0);
    REQUIRE(voiceLink_parse(msg, len, &cmd, &seq) == 0);
    CHECK(cmd == VOICE_LINK_START);
    len = voiceLink_build(msg, VOICE_LINK_END, 3, nullptr, 0);
    REQUIRE(voiceLink_parse(msg, len, &cmd, &seq) == 0);
    CHECK(cmd == VOICE_LINK_END);

    // Malformed: short, a partial frame, frames on END, unknown command
    CHECK(voiceLink_parse(msg, 1, &cmd, &seq) == -1);
    len = voiceLink_build(msg, VOICE_LINK_DATA, 0, frames, 1);
    CHECK(voiceLink_parse(msg, len - 1, &cmd, &seq) == -1);
    msg[0] = VOICE_LINK_END;
    CHECK(voiceLink_parse(msg, len, &cmd, &seq) == -1);
    msg[0] = 9;
    CHECK(voiceLink_parse(msg, VOICE_LINK_HDR, &cmd, &seq) == -1);
}

TEST_CASE("ID-5100 DSP PCM frames: 0x17 out, 0x18 in", "[id5100][voice]")
{
    int16_t s[DSPPCM_SAMPLES];
    for (int i = 0; i < DSPPCM_SAMPLES; i++)
        s[i] = static_cast<int16_t>(i * 409 - 16000);
    s[0] = -32768;
    s[1] = 32767;

    // Stock's player frame: A5 17 id seq (big-endian), samples LE, FF
    uint8_t f[DSPPCM_FRAME_LEN];
    REQUIRE(dspPcm_build(f, 0x1234, s) == 166);
    CHECK(f[0] == 0xA5);
    CHECK(f[0] == 166 - 1);
    CHECK(f[1] == OP_PCM_IN);
    CHECK(f[2] == 0);
    CHECK(f[3] == 0x12);
    CHECK(f[4] == 0x34);
    CHECK(f[5] == 0x00);
    CHECK(f[6] == 0x80);
    CHECK(f[7] == 0xFF);
    CHECK(f[8] == 0x7F);
    CHECK(f[165] == 0xFF);

    // Stock's recorder frame, after its opcode: flags id seq, samples LE
    uint8_t p[DSPPCM_MIC_PAYLOAD];
    p[0] = 0;
    p[1] = 0;
    p[2] = 0xBE;
    p[3] = 0xEF;
    std::memcpy(&p[4], &f[5], 160);
    int16_t got[DSPPCM_SAMPLES];
    uint16_t seq = 0;
    REQUIRE(dspPcm_parseMic(p, sizeof(p), got, &seq) == 0);
    CHECK(seq == 0xBEEF);
    CHECK(std::memcmp(got, s, sizeof(s)) == 0);
    CHECK(dspPcm_parseMic(p, sizeof(p) - 1, got, &seq) == -EINVAL);

    // The wire lengths both sides agree on (id5100-dsp docs/protocol.md)
    CHECK(DSPPCM_MIC_PAYLOAD + 2 == 0xA6);
}
