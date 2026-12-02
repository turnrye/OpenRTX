/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/DataTrellis.hpp"
#include <cstring>
#include <algorithm>

#ifdef CONFIG_P25


using namespace P25;

namespace
{

/*
 * Rate 1/2 trellis, TIA-102.BAAA-B table 12: state = previous input dibit,
 * each input emits a constellation point (an output dibit pair), 0..3
 * valued. The machine has the property that the current input is the next
 * state.
 */
constexpr uint8_t TRELLIS12[4][4][2] = {
    {{0, 2}, {3, 0}, {0, 1}, {3, 3}},
    {{3, 2}, {0, 0}, {3, 1}, {0, 3}},
    {{2, 1}, {1, 3}, {2, 2}, {1, 0}},
    {{1, 1}, {2, 3}, {1, 2}, {2, 0}},
};

inline unsigned popcount4(const unsigned x)
{
    unsigned n = 0;
    for (unsigned v = x; v != 0; v >>= 1)
        n += v & 1U;
    return n;
}

} // namespace

void P25::trellisWrap(const uint8_t *info, uint8_t *coded)
{
    uint8_t pairs[PDU_CODED_BYTES][2];
    unsigned state = 0;
    for (unsigned k = 0; k < PDU_CODED_BYTES; k++) {
        // The 49th input is the %00 flush dibit.
        const unsigned in =
            (k < 48) ? ((info[k >> 2] >> (6 - 2 * (k & 3))) & 0x03U) : 0;
        pairs[k][0] = TRELLIS12[state][in][0];
        pairs[k][1] = TRELLIS12[state][in][1];
        state = in;
    }

    // Interleaver, 5.3.1 / p25craft data_interleave: the 49 dibit pairs
    // leave in ascending order of (pair index mod 4), stable.
    unsigned q = 0;
    for (unsigned r = 0; r < 4; r++) {
        for (unsigned p = r; p < PDU_CODED_BYTES; p += 4) {
            coded[q] = static_cast<uint8_t>((pairs[p][0] << 2) | pairs[p][1]);
            q += 1;
        }
    }
}

void P25::trellisUnwrap(const uint8_t *coded, uint8_t *info)
{
    memset(info, 0, PDU_INFO_BYTES);

    // Deinterleave back into pair order.
    uint8_t pairs[PDU_CODED_BYTES][2];
    unsigned q = 0;
    for (unsigned r = 0; r < 4; r++) {
        for (unsigned p = r; p < PDU_CODED_BYTES; p += 4) {
            pairs[p][0] = (coded[q] >> 2) & 0x03U;
            pairs[p][1] = coded[q] & 0x03U;
            q += 1;
        }
    }

    // Viterbi over the 4-state trellis, 49 received pair stages. The next
    // state is the input itself, so the survivor search is: for every
    // target state, the best previous state feeding into it.
    uint16_t pm[4] = {0, 0xFFF0U, 0xFFF0U, 0xFFF0U}; // the encoder starts in state 0
    uint8_t prev[PDU_CODED_BYTES][4];
    for (unsigned k = 0; k < PDU_CODED_BYTES; k++) {
        const unsigned rx = (pairs[k][0] << 2) | pairs[k][1];
        uint16_t npm[4];
        for (unsigned d = 0; d < 4; d++) {
            unsigned best = 0;
            uint16_t bestCost = 0xFFFFU;
            for (unsigned s = 0; s < 4; s++) {
                const unsigned bm = popcount4(((TRELLIS12[s][d][0] << 2) |
                                               TRELLIS12[s][d][1]) ^
                                              rx);
                const uint16_t cost = pm[s] + bm;
                if (cost < bestCost) {
                    bestCost = cost;
                    best = s;
                }
            }
            npm[d] = bestCost;
            prev[k][d] = static_cast<uint8_t>(best);
        }
        for (unsigned d = 0; d < 4; d++)
            pm[d] = npm[d];
    }

    // The flush dibit forces every path to end in state 0.
    unsigned state = 0;
    for (unsigned k = PDU_CODED_BYTES; k-- > 0;) {
        const unsigned in = state;
        state = prev[k][in];
        if (k >= 48)
            continue; // the flush input is not information
        info[k >> 2] &= static_cast<uint8_t>(~(0x03U << (6 - 2 * (k & 3))));
        info[k >> 2] |= static_cast<uint8_t>(in << (6 - 2 * (k & 3)));
    }
}

uint32_t P25::crc32Update(uint32_t state, const uint8_t *data, size_t len)
{
    uint64_t crc = state;
    for (size_t i = 0; i < len; i++) {
        for (unsigned b = 8; b-- > 0;) {
            crc <<= 1;
            if (((crc >> 32) ^ ((data[i] >> b) & 1U)) & 1U)
                crc ^= 0x04C11DB7ULL;
        }
    }
    return static_cast<uint32_t>(crc & 0xFFFFFFFFU);
}

namespace
{

inline unsigned slotOfDibit(const unsigned k)
{
    return (k / 35) * 36 + (k % 35);
}

inline uint8_t slotValue(const uint8_t *unit, unsigned slot)
{
    const unsigned bit = 2 * slot;
    return static_cast<uint8_t>(
        (((unit[bit >> 3] >> (7 - (bit & 7))) & 1U) << 1) |
        ((unit[(bit + 1) >> 3] >> (7 - ((bit + 1) & 7))) & 1U));
}

inline void slotWrite(uint8_t *unit, unsigned slot, uint8_t value)
{
    const unsigned bit = 2 * slot;
    for (unsigned k = 0; k < 2; k++) {
        const unsigned mask = 0x80U >> ((bit + k) & 7U);
        if (((value >> (1 - k)) & 1U) != 0U)
            unit[(bit + k) >> 3] |= mask;
        else
            unit[(bit + k) >> 3] &= static_cast<uint8_t>(~mask);
    }
}

} // namespace

void P25::trellisUnwrapSoft(const uint8_t *coded, const uint8_t *softBits,
                            uint8_t *info)
{
    memset(info, 0, PDU_INFO_BYTES);

    // Deinterleave dibit pairs and carry each pair's four bit reliabilities
    // along, in pair order.
    uint8_t pairs[PDU_CODED_BYTES][2];
    uint8_t conf[PDU_CODED_BYTES][4];
    unsigned q = 0;
    for (unsigned r = 0; r < 4; r++) {
        for (unsigned p = r; p < PDU_CODED_BYTES; p += 4) {
            pairs[p][0] = (coded[q] >> 2) & 0x03U;
            pairs[p][1] = coded[q] & 0x03U;
            for (unsigned i = 0; i < 4; i++)
                conf[p][i] = softBits[4 * q + i];
            q += 1;
        }
    }

    // Soft Viterbi: each of the four bits of the emitted dibit pair pays
    // its own reliability when the branch agrees with the slice and its
    // unreliability when it does not, so a disagreement on a marginal
    // sample costs little while a confident bit is expensive to flip.
    uint16_t pm[4] = {0, 0xF000U, 0xF000U, 0xF000U};
    uint8_t prev[PDU_CODED_BYTES][4];
    for (unsigned k = 0; k < PDU_CODED_BYTES; k++) {
        const unsigned obs[4] = {(pairs[k][0] >> 1) & 1U, pairs[k][0] & 1U,
                                 (pairs[k][1] >> 1) & 1U, pairs[k][1] & 1U};
        uint16_t npm[4];
        for (unsigned d = 0; d < 4; d++) {
            unsigned best = 0;
            uint16_t bestCost = 0xFFFFU;
            for (unsigned s = 0; s < 4; s++) {
                const unsigned exp2[4] = {
                    (TRELLIS12[s][d][0] >> 1) & 1U, TRELLIS12[s][d][0] & 1U,
                    (TRELLIS12[s][d][1] >> 1) & 1U, TRELLIS12[s][d][1] & 1U};
                unsigned bm = 0;
                for (unsigned i = 0; i < 4; i++)
                    bm += (exp2[i] == obs[i])
                              ? (255U - conf[k][i])
                              : conf[k][i];
                const uint16_t cost = pm[s] + static_cast<uint16_t>(bm);
                if (cost < bestCost) {
                    bestCost = cost;
                    best = s;
                }
            }
            npm[d] = bestCost;
            prev[k][d] = static_cast<uint8_t>(best);
        }
        for (unsigned d = 0; d < 4; d++)
            pm[d] = npm[d];
    }

    unsigned state = 0;
    for (unsigned k = PDU_CODED_BYTES; k-- > 0;) {
        const unsigned in = state;
        state = prev[k][in];
        if (k >= 48)
            continue; // the flush input is not information
        info[k >> 2] &= static_cast<uint8_t>(~(0x03U << (6 - 2 * (k & 3))));
        info[k >> 2] |= static_cast<uint8_t>(in << (6 - 2 * (k & 3)));
    }
}

void P25::pduSpreadBlock(uint8_t *unit, size_t blockIndex,
                         const uint8_t *coded)
{
    for (unsigned j = 0; j < PDU_CODED_DIBITS; j++) {
        const unsigned k =
            static_cast<unsigned>(56 + PDU_CODED_DIBITS * blockIndex + j);
        const uint8_t v = static_cast<uint8_t>(
            (j & 1U) == 0U ? (coded[j >> 1] >> 2) : (coded[j >> 1] & 0x03U));
        slotWrite(unit, slotOfDibit(k), v);
    }
}

void P25::pduCollectSoft(const uint8_t *soft, size_t blockIndex, uint8_t *out)
{
    for (unsigned j = 0; j < PDU_CODED_DIBITS; j++) {
        const unsigned k =
            static_cast<unsigned>(56 + PDU_CODED_DIBITS * blockIndex + j);
        const unsigned slot = slotOfDibit(k);
        out[4 * (j >> 1) + ((j & 1U) == 0U ? 0U : 2U)] = soft[2 * slot];
        out[4 * (j >> 1) + ((j & 1U) == 0U ? 1U : 3U)] = soft[2 * slot + 1];
    }
}

void P25::pduCollectBlock(const uint8_t *unit, size_t blockIndex,
                          uint8_t *coded)
{
    for (unsigned j = 0; j < PDU_CODED_DIBITS; j++) {
        const unsigned k =
            static_cast<unsigned>(56 + PDU_CODED_DIBITS * blockIndex + j);
        const uint8_t v = slotValue(unit, slotOfDibit(k));
        if ((j & 1U) == 0U)
            coded[j >> 1] = static_cast<uint8_t>(v << 2);
        else
            coded[j >> 1] |= v;
    }
}

#endif /* CONFIG_P25 */

