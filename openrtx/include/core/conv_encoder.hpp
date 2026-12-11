/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef CONV_ENCODER_H
#define CONV_ENCODER_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

/**
 * Encoder of a rate 1/2 convolutional code: each input bit gives two coded
 * bits, the parity of the shift register under each generator. A generator
 * has one bit per tap, bit i taking the input bit delayed by i, so bit 0 is
 * the bit being encoded: octal 7 (1 + D + D^2) is 0x07 and octal 5
 * (1 + D^2) is 0x05. The Viterbi class decodes the same codes.
 *
 * @tparam K: constraint length, the number of taps.
 * @tparam G1: generator of the first coded bit of each pair.
 * @tparam G2: generator of the second coded bit of each pair.
 */
template <size_t K, uint32_t G1, uint32_t G2>
class ConvEncoder
{
public:
    static_assert((K >= 2) && (K <= 16), "Unsupported constraint length");
    static_assert((G1 < (1u << K)) && (G2 < (1u << K)),
                  "A generator is longer than the constraint length");

    /**
     * Constructor.
     */
    ConvEncoder() : reg(0)
    {
    }

    /**
     * Destructor.
     */
    ~ConvEncoder()
    {
    }

    /**
     * Clear the shift register, as at the start of a code block.
     */
    void reset()
    {
        reg = 0;
    }

    /**
     * Encode a bit.
     *
     * @param bit: input bit, 0 or 1.
     * @return the G1 coded bit in bit 0, the G2 coded bit in bit 1.
     */
    uint8_t encode(const uint8_t bit)
    {
        reg = ((reg << 1) | (bit & 1u)) & REG_MASK;

        return parity(reg & G1) | static_cast<uint8_t>(parity(reg & G2) << 1);
    }

    /**
     * Get the parity of a word.
     *
     * @param word: word.
     * @return 1 for an odd number of ones, 0 for an even number.
     */
    static uint8_t parity(uint32_t word)
    {
        uint8_t p = 0;

        while (word != 0) {
            p ^= 1;
            word &= word - 1;
        }

        return p;
    }

private:
    static constexpr uint32_t REG_MASK = (1u << K) - 1u;

    uint32_t reg; ///< The last K input bits, the newest in bit 0.
};

#endif /* CONV_ENCODER_H */
