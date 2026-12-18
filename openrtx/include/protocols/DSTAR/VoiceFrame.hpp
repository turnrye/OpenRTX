/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_VOICE_FRAME_H
#define DSTAR_VOICE_FRAME_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DSTAR/Constants.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

namespace DStar
{

/**
 * The voice field of a DV frame: 72 bits carrying the 48 parameter bits of
 * one 20 ms frame of the AMBE 3600x2400 speech coder (JARL 4.1.2b). The
 * bits make three 24-bit words, interleaved over the field: C0, an extended
 * Golay (24,12) code word; C1, another one whitened with a sequence seeded
 * from C0's data; C2, unprotected. The parameters are the fields b0 to b8
 * (7, 4, 6, 9, 7, 4, 4, 4 and 4 bits, b8's lowest bit not sent).
 *
 * This is the frame's FEC and bit map only, enough to tell what a frame
 * is and how many errors it had without a vocoder: no speech coding.
 */
class VoiceFrame
{
public:
    /**
     * What a frame carries, by its pitch field b0.
     */
    enum class Kind : uint8_t {
        SPEECH,  ///< A frame of speech, b0 0 to 123.
        SILENCE, ///< The silence frame, b0 124 (JARL 6.6).
        TONE,    ///< A tone, b0 126: a DTMF digit or a single tone.
        BAD,     ///< A lost frame: C0 past correction, or b0 125 or 127.
    };

    static constexpr size_t FIELDS = 9; ///< Parameter fields b0 to b8.

    /**
     * Constructor.
     */
    VoiceFrame();

    /**
     * Destructor.
     */
    ~VoiceFrame();

    /**
     * Read a voice field: correct its two Golay words and take its
     * parameter fields apart.
     *
     * @param voice: VOICE_SIZE bytes, in air order.
     * @return what the frame carries.
     */
    Kind unpack(const uint8_t *voice);

    /**
     * Build a voice field from parameter fields, with its FEC.
     *
     * @param fields: b0 to b8.
     * @param voice: VOICE_SIZE bytes, in air order.
     */
    static void pack(const std::array<uint16_t, FIELDS> &fields,
                     uint8_t *voice);

    /**
     * Build a lost voice field: C0 past correction, which a decoder
     * conceals as it conceals a frame lost on the air, repeating the frame
     * before and then muting.
     *
     * @param voice: VOICE_SIZE bytes, in air order.
     */
    static void packLost(uint8_t *voice);

    /**
     * Get the parameter fields of the last frame read.
     *
     * @return b0 to b8; with C0 past correction, as received.
     */
    const std::array<uint16_t, FIELDS> &fields() const
    {
        return b;
    }

    /**
     * Get the bits the FEC corrected in the last frame read.
     *
     * @return 0 to 6, 4 more for each word past correction.
     */
    uint8_t bitErrors() const
    {
        return errors;
    }

    /**
     * Get what the last frame read carries.
     *
     * @return what unpack() returned.
     */
    Kind kind() const
    {
        return frameKind;
    }

    /**
     * Check if the last frame read is to be played muted: a silence or a
     * tone, which are no speech.
     *
     * @return true for a silence or a tone frame.
     */
    bool muted() const
    {
        return (frameKind == Kind::SILENCE) || (frameKind == Kind::TONE);
    }

private:
    /**
     * Read one of the three words of a voice field.
     *
     * @param voice: VOICE_SIZE bytes.
     * @param word: 0 for C0, 1 for C1, 2 for C2.
     * @return the word, its first bit the most significant.
     */
    static uint32_t readWord(const uint8_t *voice, const size_t word);

    /**
     * Write one of the three words of a voice field.
     *
     * @param voice: VOICE_SIZE bytes, the word's bits cleared.
     * @param word: 0 for C0, 1 for C1, 2 for C2.
     * @param value: the word, its first bit the most significant.
     */
    static void writeWord(uint8_t *voice, const size_t word,
                          const uint32_t value);

    /**
     * Get the air position of a bit of a word.
     *
     * @param word: 0 for C0, 1 for C1, 2 for C2.
     * @param bit: bit of the word, 0 the first and most significant.
     * @return the bit's position in the voice field, in air order.
     */
    static size_t position(const size_t word, const size_t bit);

    /**
     * Compute the whitening of C1.
     *
     * @param seed: C0's 12 data bits.
     * @return the 24 bits XORed with C1.
     */
    static uint32_t whitening(const uint16_t seed);

    /// Bits of a word.
    static constexpr size_t WORD_BITS = 24;

    /// Bits a word gives to each row of the interleaver.
    static constexpr size_t ROW_BITS = 12;

    /// Bits of a row of the interleaver: two from each word in turn.
    static constexpr size_t ROW_STRIDE = 6;

    /// A Golay word past correction counts as this many errors.
    static constexpr uint8_t FAILED_ERRORS = 4;

    /// C0 of a lost frame: four errors from the code word 0, which the
    /// extended Golay code detects and never corrects.
    static constexpr uint32_t LOST_C0 = 0xF00000;

    /// b0 of the silence frame, the first that is not speech, and of a
    /// tone frame.
    static constexpr uint16_t B0_SILENCE = 124;
    static constexpr uint16_t B0_TONE = 126;

    std::array<uint16_t, FIELDS> b; ///< b0 to b8 of the last frame read.
    uint8_t errors;                 ///< Bits corrected in the last frame.
    Kind frameKind;                 ///< What the last frame carries.
};

} /* DStar */

#endif /* DSTAR_VOICE_FRAME_H */
