/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TRELLIS_H
#define TRELLIS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>
#include <cstring>

/**
 * A block trellis code of 48 input symbols and a null flush symbol through
 * a coder whose state is its last input: 49 constellation points, each sent
 * as two dibits, so 98 dibits, interleaved in four groups. With dibit
 * inputs, four states, it is a rate 1/2 code; with tribits, eight, a rate
 * 3/4 one.
 *
 * The symbols and the dibits are passed one per byte; packing them is the
 * protocol's business. The class has no destructor, so that a code built
 * from a constant table is itself a constant, in flash.
 *
 * @tparam STATES: values of an input symbol, the states of the coder.
 */
template <size_t STATES>
class TrellisCode
{
public:
    static constexpr size_t SYMBOLS = 48;    ///< Input symbols, flush excluded.
    static constexpr size_t POINTS = 49;     ///< Constellation points sent.
    static constexpr size_t DIBITS = 98;     ///< Dibits sent.
    static constexpr uint8_t SOFT_MAX = 255; ///< Reliability of a sure bit.

    /**
     * Constructor.
     *
     * @param output: for each coder state, the last input, and each input
     * symbol, the point sent as its two dibits, the first in bits 3 and 2.
     */
    constexpr TrellisCode(const uint8_t (&output)[STATES][STATES]) :
        output(output)
    {
    }

    /**
     * Encode a block.
     *
     * @param symbols: the SYMBOLS input symbols.
     * @param dibits: the DIBITS dibits, in the order they are sent.
     */
    void encode(const uint8_t *symbols, uint8_t *dibits) const
    {
        uint8_t points[POINTS];
        uint8_t state = 0;

        for (size_t i = 0; i < POINTS; i++) {
            const uint8_t input = (i < SYMBOLS) ? symbols[i] : 0;
            points[i] = output[state][input];
            state = input;
        }

        for (size_t k = 0; k < DIBITS; k++) {
            const size_t pos = deinterleave(k);
            const unsigned shift = ((pos % 2) == 0) ? 2 : 0;
            dibits[k] = (points[pos / 2] >> shift) & 0x03;
        }
    }

    /**
     * Decode a block with a Viterbi decoder. A branch bit agreeing with the
     * bit received costs its unreliability, a disagreeing one its
     * reliability: with every bit at SOFT_MAX, the hard decision, the cost
     * is SOFT_MAX per bit in error.
     *
     * @param dibits: the DIBITS dibits, in the order they are sent.
     * @param soft: the reliability of each of their bits, two per dibit,
     * the high one first, from 0 to SOFT_MAX; nullptr for a hard decision.
     * @param symbols: the SYMBOLS decoded symbols.
     * @return the cost of the decoded path.
     */
    uint32_t decode(const uint8_t *dibits, const uint8_t *soft,
                    uint8_t *symbols) const;

    /**
     * Position at the coder output of each dibit as sent: the output is
     * read out in four groups of dibit pairs, pairs 0, 4, 8 ... first, then
     * 1, 5, 9 ..., then 2, 6 ... and 3, 7 ...
     *
     * @param index: index of the dibit as sent.
     * @return index of the dibit at the coder output.
     */
    static size_t deinterleave(const size_t index)
    {
        const size_t pair = index / 2;
        size_t group;
        size_t row;

        if (pair < COLUMNS) {
            group = 0;
            row = pair;
        } else {
            group = 1 + ((pair - COLUMNS) / (COLUMNS - 1));
            row = (pair - COLUMNS) % (COLUMNS - 1);
        }

        return (8 * row) + (2 * group) + (index % 2);
    }

private:
    static constexpr size_t COLUMNS = 13; ///< Columns of the interleaver.
    static constexpr uint32_t UNREACHED = UINT32_MAX; ///< Metric of no path.

    const uint8_t (&output)[STATES][STATES]; ///< Point of each transition.
};

template <size_t STATES>
uint32_t TrellisCode<STATES>::decode(const uint8_t *dibits, const uint8_t *soft,
                                     uint8_t *symbols) const
{
    // The points received, in coder order, and the reliability of their
    // four bits.
    uint8_t points[POINTS] = {};
    uint8_t conf[POINTS][4];
    for (size_t k = 0; k < DIBITS; k++) {
        const size_t pos = deinterleave(k);
        const size_t bit = 2 * (pos % 2);
        points[pos / 2] |= static_cast<uint8_t>(dibits[k] << (2 - bit));
        conf[pos / 2][bit] = (soft != nullptr) ? soft[2 * k] : SOFT_MAX;
        conf[pos / 2][bit + 1] = (soft != nullptr) ? soft[(2 * k) + 1] :
                                                     SOFT_MAX;
    }

    // Survivor of each state: its path metric, and the state it came from
    // at every step; the state is the input that led to it.
    uint32_t metric[STATES];
    uint8_t from[POINTS][STATES];
    for (size_t s = 0; s < STATES; s++)
        metric[s] = (s == 0) ? 0 : UNREACHED;

    for (size_t i = 0; i < POINTS; i++) {
        uint32_t next[STATES];
        for (size_t s = 0; s < STATES; s++)
            next[s] = UNREACHED;

        for (uint8_t s = 0; s < STATES; s++) {
            if (metric[s] == UNREACHED)
                continue;

            for (uint8_t input = 0; input < STATES; input++) {
                const uint8_t diff = output[s][input] ^ points[i];
                uint32_t m = metric[s];
                for (size_t b = 0; b < 4; b++) {
                    const bool flipped = ((diff >> (3 - b)) & 1) != 0;
                    m += flipped ? conf[i][b] : (SOFT_MAX - conf[i][b]);
                }

                if (m < next[input]) {
                    next[input] = m;
                    from[i][input] = s;
                }
            }
        }

        memcpy(metric, next, sizeof(metric));
    }

    // The flush symbol leaves the coder in state 0: trace back from there.
    uint8_t state = 0;
    for (size_t i = POINTS - 1; i > 0; i--) {
        state = from[i][state];
        symbols[i - 1] = state;
    }

    return metric[0];
}

#endif // TRELLIS_H
