/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef VITERBI_H
#define VITERBI_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/conv_encoder.hpp"
#include <array>
#include <cstddef>
#include <cstdint>

/**
 * Soft decision Viterbi decoder of a rate 1/2 convolutional code, generic
 * over the constraint length and the generators, with the generator
 * convention of ConvEncoder. Hard decisions are soft ones at full
 * confidence.
 *
 * Each coded bit comes in as a soft bit, 0 a confident 0 and SOFT_ONE a
 * confident 1; the cost of a branch is the distance of the two soft bits
 * from the bits the branch would have sent. The code starts in state zero.
 *
 * @tparam K: constraint length.
 * @tparam G1: generator of the first coded bit of each pair.
 * @tparam G2: generator of the second coded bit of each pair.
 * @tparam STEPS: most input bits a block can hold, tail bits included.
 */
template <size_t K, uint32_t G1, uint32_t G2, size_t STEPS>
class Viterbi
{
public:
    /// Soft bit of a confident 1; a confident 0 is 0.
    static constexpr uint8_t SOFT_ONE = 255;

    /**
     * Constructor.
     */
    Viterbi()
    {
    }

    /**
     * Destructor.
     */
    ~Viterbi()
    {
    }

    /**
     * Decode a block.
     *
     * @param in: function returning the soft bit of a coded bit, given its
     * index from 0 to 2 * steps - 1: the G1 bit of input bit t is 2t, the G2
     * bit 2t + 1.
     * @param steps: input bits in the block, at most STEPS.
     * @param terminated: true if the block ends with K - 1 zero tail bits,
     * so its path ends in state zero.
     * @param out: function taking each decoded bit, given its index and its
     * value, from the last to the first; tail bits included.
     * @return the distance of the decoded path from the input: SOFT_ONE per
     * bit corrected for a hard input.
     */
    template <typename Input, typename Output>
    uint32_t decode(const Input &in, const size_t steps, const bool terminated,
                    const Output &out)
    {
        metrics.fill(UNREACHED);
        metrics[0] = 0;

        for (size_t t = 0; t < steps; t++) {
            const uint8_t s1 = in(2 * t);
            const uint8_t s2 = in((2 * t) + 1);
            std::array<uint32_t, STATES> next;

            for (size_t ns = 0; ns < STATES; ns++) {
                const uint32_t m0 = branch(0, ns, s1, s2);
                const uint32_t m1 = branch(1, ns, s1, s2);
                const bool fromOne = (m1 < m0);

                next[ns] = fromOne ? m1 : m0;
                setSurvivor((t * STATES) + ns, fromOne);
            }

            metrics = next;
        }

        size_t state = 0;
        if (terminated == false) {
            for (size_t s = 1; s < STATES; s++) {
                if (metrics[s] < metrics[state])
                    state = s;
            }
        }

        const uint32_t distance = metrics[state];

        for (size_t t = steps; t-- > 0;) {
            out(t, static_cast<uint8_t>(state & 1u));
            const size_t oldest = survivor((t * STATES) + state);
            state = (state >> 1) | (oldest << (K - 2));
        }

        return distance;
    }

private:
    static constexpr size_t STATES = static_cast<size_t>(1) << (K - 1);
    static constexpr uint32_t UNREACHED = UINT32_MAX / 4;

    using Encoder = ConvEncoder<K, G1, G2>;

    /**
     * Get the path metric through a branch into a state.
     *
     * @param oldest: the bit leaving the register on the branch, which
     * tells the two predecessors of the state apart.
     * @param ns: state the branch leads to.
     * @param s1: soft G1 bit received.
     * @param s2: soft G2 bit received.
     * @return the metric of the predecessor plus the cost of the branch.
     */
    uint32_t branch(const uint32_t oldest, const size_t ns, const uint8_t s1,
                    const uint8_t s2) const
    {
        const size_t prev = (ns >> 1) | (oldest << (K - 2));
        const uint32_t reg = static_cast<uint32_t>(ns) | (oldest << (K - 1));
        const uint8_t e1 = Encoder::parity(reg & G1) ? SOFT_ONE : 0;
        const uint8_t e2 = Encoder::parity(reg & G2) ? SOFT_ONE : 0;

        return metrics[prev] + distance(s1, e1) + distance(s2, e2);
    }

    /**
     * Record which predecessor a state was reached from.
     *
     * @param i: step times STATES plus the state.
     * @param fromOne: true if the predecessor had a 1 leaving the register.
     */
    void setSurvivor(const size_t i, const bool fromOne)
    {
        const uint32_t mask = 1u << (i % 32);

        if (fromOne)
            survivors[i / 32] |= mask;
        else
            survivors[i / 32] &= ~mask;
    }

    /**
     * Get which predecessor a state was reached from.
     *
     * @param i: step times STATES plus the state.
     * @return 1 if the predecessor had a 1 leaving the register, else 0.
     */
    size_t survivor(const size_t i) const
    {
        return (survivors[i / 32] >> (i % 32)) & 1u;
    }

    /**
     * Get the distance between two soft bits.
     *
     * @param a: soft bit.
     * @param b: soft bit.
     * @return their absolute difference.
     */
    static uint32_t distance(const uint8_t a, const uint8_t b)
    {
        return (a > b) ? (a - b) : (b - a);
    }

    std::array<uint32_t, STATES> metrics; ///< Path metric of each state.

    /// Bit per step and state: the predecessor had a 1 leaving the register.
    std::array<uint32_t, ((STEPS * STATES) + 31) / 32> survivors;
};

template <size_t K, uint32_t G1, uint32_t G2, size_t STEPS>
constexpr uint8_t Viterbi<K, G1, G2, STEPS>::SOFT_ONE;

template <size_t K, uint32_t G1, uint32_t G2, size_t STEPS>
constexpr size_t Viterbi<K, G1, G2, STEPS>::STATES;

template <size_t K, uint32_t G1, uint32_t G2, size_t STEPS>
constexpr uint32_t Viterbi<K, G1, G2, STEPS>::UNREACHED;

#endif /* VITERBI_H */
