/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * The bit map and FEC of the AMBE 3600x2400 frame are not in the JARL
 * standard. They are taken from MMDVMHost's AMBEFEC.cpp (DSTAR_A_TABLE to
 * DSTAR_C_TABLE, the interleaver as a formula here; regenerateDStar()) and
 * from RadioFoundry's docs/spec/mbe-2400.md, section 3 (the fields in the
 * words, the whitening of C1):
 * https://github.com/g4klx/MMDVMHost/blob/master/AMBEFEC.cpp
 * https://github.com/RadioFoundry/RadioFoundry/blob/main/docs/spec/mbe-2400.md
 */

#include "protocols/DSTAR/VoiceFrame.hpp"
#include "core/golay.h"
#include <cstring>

using namespace DStar;

constexpr size_t VoiceFrame::FIELDS;

VoiceFrame::VoiceFrame() : errors(0), frameKind(Kind::BAD)
{
    b.fill(0);
}

VoiceFrame::~VoiceFrame()
{
}

VoiceFrame::Kind VoiceFrame::unpack(const uint8_t *voice)
{
    const uint32_t w0 = readWord(voice, 0);
    const uint32_t w2 = readWord(voice, 2);
    uint32_t w1 = readWord(voice, 1);
    bool c0Failed = false;

    // C0: the most sensitive bits. Past correction, read as received.
    uint32_t pattern = golay24_errors(w0);
    if (pattern == GOLAY24_UNCORRECTABLE) {
        c0Failed = true;
        errors = FAILED_ERRORS;
        pattern = 0;
    } else {
        errors = static_cast<uint8_t>(__builtin_popcount(pattern));
    }

    const uint16_t d0 = static_cast<uint16_t>((w0 ^ pattern) >> ROW_BITS);

    // C1, once its whitening is off; past correction, its first 23 bits as
    // a Golay (23,12) code word
    w1 ^= whitening(d0);
    uint16_t d1;
    pattern = golay24_errors(w1);
    if (pattern == GOLAY24_UNCORRECTABLE) {
        errors += FAILED_ERRORS;
        d1 = golay23_decode(w1 >> 1);
    } else {
        errors += static_cast<uint8_t>(__builtin_popcount(pattern));
        d1 = static_cast<uint16_t>((w1 ^ pattern) >> ROW_BITS);
    }

    b[0] = static_cast<uint16_t>(((d0 >> 6) << 1) | (w2 & 1));
    b[1] = static_cast<uint16_t>((w2 >> 7) & 0x0F);
    b[2] = static_cast<uint16_t>((((d0 >> 2) & 0x0F) << 2) | ((w2 >> 5) & 3));
    b[3] = static_cast<uint16_t>(((d0 & 3) << 7) | ((d1 >> 7) << 2)
                                 | ((w2 >> 3) & 3));
    b[4] = static_cast<uint16_t>((((d1 >> 2) & 0x1F) << 2) | ((w2 >> 1) & 3));
    b[5] = static_cast<uint16_t>(((d1 & 3) << 2) | ((w2 >> 22) & 3));
    b[6] = static_cast<uint16_t>((w2 >> 18) & 0x0F);
    b[7] = static_cast<uint16_t>((w2 >> 14) & 0x0F);
    b[8] = static_cast<uint16_t>(((w2 >> 11) & 7) << 1);

    if (c0Failed)
        frameKind = Kind::BAD;
    else if (b[0] < B0_SILENCE)
        frameKind = Kind::SPEECH;
    else if (b[0] == B0_SILENCE)
        frameKind = Kind::SILENCE;
    else if (b[0] == B0_TONE)
        frameKind = Kind::TONE;
    else
        frameKind = Kind::BAD;

    return frameKind;
}

void VoiceFrame::pack(const std::array<uint16_t, FIELDS> &fields,
                      uint8_t *voice)
{
    const uint16_t d0 = static_cast<uint16_t>((((fields[0] >> 1) & 0x3F) << 6)
                                              | (((fields[2] >> 2) & 0x0F) << 2)
                                              | ((fields[3] >> 7) & 3));
    const uint16_t d1 = static_cast<uint16_t>((((fields[3] >> 2) & 0x1F) << 7)
                                              | (((fields[4] >> 2) & 0x1F) << 2)
                                              | ((fields[5] >> 2) & 3));
    const uint32_t w2 = ((static_cast<uint32_t>(fields[5]) & 3) << 22)
                      | ((static_cast<uint32_t>(fields[6]) & 0x0F) << 18)
                      | ((static_cast<uint32_t>(fields[7]) & 0x0F) << 14)
                      | (((static_cast<uint32_t>(fields[8]) >> 1) & 7) << 11)
                      | ((static_cast<uint32_t>(fields[1]) & 0x0F) << 7)
                      | ((static_cast<uint32_t>(fields[2]) & 3) << 5)
                      | ((static_cast<uint32_t>(fields[3]) & 3) << 3)
                      | ((static_cast<uint32_t>(fields[4]) & 3) << 1)
                      | (static_cast<uint32_t>(fields[0]) & 1);

    memset(voice, 0x00, VOICE_SIZE);
    writeWord(voice, 0, golay24_encode(d0));
    writeWord(voice, 1, golay24_encode(d1) ^ whitening(d0));
    writeWord(voice, 2, w2);
}

void VoiceFrame::packLost(uint8_t *voice)
{
    memset(voice, 0x00, VOICE_SIZE);
    writeWord(voice, 0, LOST_C0);
}

uint32_t VoiceFrame::readWord(const uint8_t *voice, const size_t word)
{
    uint32_t value = 0;

    for (size_t i = 0; i < WORD_BITS; i++) {
        const size_t pos = position(word, i);
        const uint32_t bit = (voice[pos / 8] >> (pos % 8)) & 1;
        value |= bit << (WORD_BITS - 1 - i);
    }

    return value;
}

void VoiceFrame::writeWord(uint8_t *voice, const size_t word,
                           const uint32_t value)
{
    for (size_t i = 0; i < WORD_BITS; i++) {
        const size_t pos = position(word, i);
        const uint32_t bit = (value >> (WORD_BITS - 1 - i)) & 1;
        voice[pos / 8] |= static_cast<uint8_t>(bit << (pos % 8));
    }
}

size_t VoiceFrame::position(const size_t word, const size_t bit)
{
    // MMDVMHost's tables: the words' bits go in rows, two at a time from
    // each word in turn, the first twelve bits of each word in the first
    // place of its pairs. MMDVMHost counts the bits of a byte from the most
    // significant, the air order from the least.
    const size_t mmdvm = (ROW_STRIDE * (bit % ROW_BITS)) + (bit / ROW_BITS)
                       + (2 * word);

    return (mmdvm - (mmdvm % 8)) + (7 - (mmdvm % 8));
}

uint32_t VoiceFrame::whitening(const uint16_t seed)
{
    // x0 = 16 seed, then x = 173 x + 13849 modulo 65536: bit 15 of each
    // step whitens a bit of C1, from the first
    uint32_t x = static_cast<uint32_t>(seed) << 4;
    uint32_t mask = 0;

    for (size_t i = 0; i < WORD_BITS; i++) {
        x = ((173 * x) + 13849) & 0xFFFF;
        mask |= (x >> 15) << (WORD_BITS - 1 - i);
    }

    return mask;
}
