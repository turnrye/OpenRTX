/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/Nid.hpp"
#include "hwconfig.h"
#include "core/bch.hpp"
#include "core/galois.hpp"
#include "core/reciprocal_field.hpp"

#ifdef CONFIG_P25

#include <cstring>

using namespace P25;

namespace
{

/*
 * The NID is a BCH (63,16) code word, t = 11, over GF(2^6) built on the
 * primitive polynomial x^6 + x^5 + 1, plus a parity bit. In the transmitted
 * 64-bit NID, bit n (MSB first) is: n < 16 the coefficient of x^(47 + n),
 * the information bits; 16 <= n < 63 the coefficient of x^(n - 16), the
 * parity bits; n = 63 the parity bit.
 *
 * That field is GF(2^6) on x^6 + x + 1, the field of the hex bit codes, seen
 * through 1 / alpha: one set of tables serves both codes.
 */
using Field = ReciprocalField<GaloisField<6, 0x43>>;

// g(x) coefficients, bit i = coefficient of x^i (degree 47), the LCM of the
// minimal polynomials of alpha^1 .. alpha^22 over the field above.
constexpr uint64_t GENERATOR = 0xD4DCBBD0C9B3ULL;

using Code = Bch<Field, 16, Nid::ERRORS, GENERATOR>;

/*
 * The all-ones word is a codeword: alpha^0 is not a root of g(x), so the
 * all-ones polynomial, which vanishes at every other power of alpha, is a
 * multiple of it. It decodes as NAC $FFF with DUID $F (TDULC), and a run of
 * -3 symbols forms it: discriminator clicks on a CQPSK signal, or squelch
 * tail noise, produce it after a frame sync. No system is expected to
 * transmit it, so the decoder rejects it.
 */
constexpr uint16_t ALL_ONES_NAC = 0xFFF;
constexpr uint8_t ALL_ONES_DUID = 0xF;

inline bool getBit(const uint8_t *data, const unsigned pos)
{
    return (data[pos >> 3] >> (7 - (pos & 7))) & 0x01;
}

inline void setBit(uint8_t *data, const unsigned pos, const bool value)
{
    uint8_t mask = 0x80 >> (pos & 7);
    if (value)
        data[pos >> 3] |= mask;
    else
        data[pos >> 3] &= ~mask;
}

inline void flipBit(uint8_t *data, const unsigned pos)
{
    data[pos >> 3] ^= static_cast<uint8_t>(0x80u >> (pos & 7));
}

// NID bit n, the bit of weight 2^(15 - n) of the NAC and DUID, is the
// coefficient of x^(47 + n): the code's information bits in reverse.
inline uint16_t reverse16(const uint16_t value)
{
    uint16_t out = 0;
    for (unsigned n = 0; n < 16; n++)
        out |= static_cast<uint16_t>(((value >> n) & 1) << (15 - n));

    return out;
}

// Position in the 64-bit NID of the codeword coefficient of x^degree.
inline unsigned bitOfDegree(const unsigned degree)
{
    return (degree >= 47) ? (degree - 47) : (degree + 16);
}

inline bool isAllOnes(const uint16_t nac, const uint8_t duid)
{
    return (nac == ALL_ONES_NAC) && (duid == ALL_ONES_DUID);
}

} // namespace

void Nid::encode(const uint16_t nac, const uint8_t duid, uint8_t *out)
{
    const uint16_t info = ((nac & 0x0FFF) << 4) | (duid & 0x0F);
    const uint64_t code = Code::encode(reverse16(info));

    memset(out, 0x00, BYTES);
    for (unsigned degree = 0; degree < Code::N; degree++) {
        bool bit = (code >> degree) & 1;
        setBit(out, bitOfDegree(degree), bit);
    }

    /*
     * Parity bit (NID bit 63) is defined per data unit class by TIA-102.BAAC:
     * set on the voice units (LDU1, LDU2), clear on the others. It is NOT a
     * parity of the codeword bits - verified off air against a factory
     * transmitter (EF Johnson, 2026-11-06 bench captures): the factory words
     * mix even and odd ones-counts at parity 0. OP25's framer enforces this
     * rule and silently drops voice NIDs that carry 0; dsd-fme and MMDVM
     * ignore the bit.
     */
    setBit(out, 63, duid == DUID_LDU1 || duid == DUID_LDU2);
}

namespace
{

// Hard-decision BCH decode of one candidate 8-byte NID.
bool decodeHard(const uint8_t *in, uint16_t &nac, uint8_t &duid)
{
    uint64_t word = 0;
    for (unsigned degree = 0; degree < Code::N; degree++) {
        if (getBit(in, bitOfDegree(degree)))
            word |= 1ULL << degree;
    }

    if (Code::decode(word) < 0)
        return false;

    const uint16_t info = reverse16(static_cast<uint16_t>(word >> 47));
    nac = info >> 4;
    duid = info & 0x0F;

    return true;
}

} // namespace

/*
 * Chase-lite, list style: try the raw word; if the hard decode fails,
 * decode again with each of the least reliable bits flipped alone, then
 * with the worst eight flipped pairwise. A candidate is accepted only
 * where the syndrome machinery accepts it, and among accepted candidates
 * the winner is the one whose re-encoded codeword differs from the
 * received word by the least TOTAL reliability: near-threshold error
 * counts let plain Berlekamp-Massey occasionally settle on a neighbouring
 * codeword, and a wrong neighbour is always far from the received word in
 * reliability-weighted terms while the true one is close. (The same reason
 * soft information pays: hard decisions ask "which codeword?", soft ones
 * also ask "how sure were you?".)
 */
bool Nid::decode(const uint8_t *in, uint16_t &nac, uint8_t &duid,
                 const uint8_t *reliability)
{
    if (decodeHard(in, nac, duid))
        return isAllOnes(nac, duid) == false;
    if (reliability == nullptr)
        return false;

    // Positions ordered worst-first (insertion sort; 64 entries).
    uint8_t order[64];
    for (unsigned i = 0; i < 64; i++)
        order[i] = static_cast<uint8_t>(i);
    for (unsigned i = 1; i < 64; i++) {
        uint8_t key = order[i];
        int j = static_cast<int>(i) - 1;
        while ((j >= 0) && (reliability[order[j]] > reliability[key])) {
            order[j + 1] = order[j];
            j -= 1;
        }
        order[j + 1] = key;
    }

    bool found = false;
    uint32_t bestCost = 0;
    uint16_t bestNac = 0;
    uint8_t bestDuid = 0;

    // Acceptance limit: a candidate's mismatch mass must stay under a
    // sixth of the total reliability. The true codeword mismatches the
    // received word only in error positions, which are low-reliability by
    // construction (an error takes a symbol across a boundary, so its
    // margin is small); a wrong clean decode sits at a codeword-to-
    // codeword distance landing on essentially random positions, whose
    // average reliability is the mean of the whole vector. The ratio
    // between the two masses, not their absolute size, is what accepts.
    uint32_t total = 0;
    for (unsigned i = 0; i < 63; i++)
        total += reliability[i];
    const uint32_t limit = total / 6;

    auto consider = [&](const uint8_t *cand, unsigned extraFlips) {
        uint16_t n;
        uint8_t d;
        if (!decodeHard(cand, n, d) || isAllOnes(n, d))
            return;
        // Reliability-weighted distance between the received word and the
        // codeword this candidate decodes to.
        uint8_t cw[BYTES];
        encode(n, d, cw);
        uint32_t cost = 0;
        for (unsigned i = 0; i < 63; i++)
            if (getBit(cw, i) != getBit(cand, i))
                cost += reliability[i];
        if (cost > limit)
            return;
        // A small bonus breaks ties toward the fewer artificial flips.
        cost *= 16;
        cost += extraFlips;
        if (!found || cost < bestCost) {
            found = true;
            bestCost = cost;
            bestNac = n;
            bestDuid = d;
        }
    };

    uint8_t cand[BYTES];

    // Single flips, worst first.
    for (unsigned i = 0; i < 64; i++) {
        memcpy(cand, in, BYTES);
        flipBit(cand, order[i]);
        consider(cand, 1);
    }

    // Pairwise flips among the worst eight.
    constexpr unsigned PAIR_POOL = 8;
    for (unsigned i = 0; i < PAIR_POOL; i++) {
        for (unsigned j = i + 1; j < PAIR_POOL; j++) {
            memcpy(cand, in, BYTES);
            flipBit(cand, order[i]);
            flipBit(cand, order[j]);
            consider(cand, 2);
        }
    }

    if (found) {
        nac = bestNac;
        duid = bestDuid;
    }
    return found;
}

void Nid::fromFrame(const uint8_t *frame, uint8_t *out)
{
    unsigned n = 0;
    for (unsigned i = 48; i < 114; i++) {
        if ((i == 70) || (i == 71))
            continue;
        setBit(out, n, getBit(frame, i));
        n += 1;
    }
}

void Nid::toFrame(const uint8_t *in, uint8_t *frame)
{
    unsigned n = 0;
    for (unsigned i = 48; i < 114; i++) {
        if ((i == 70) || (i == 71))
            continue;
        setBit(frame, i, getBit(in, n));
        n += 1;
    }
}

size_t Nid::frameBytes(const uint8_t duid)
{
    switch (duid) {
        case DUID_HDU:
            return 99;
        case DUID_TDU:
            return 18;
        case DUID_LDU1:
        case DUID_LDU2:
            return 216;
        case DUID_TDULC:
            return 54;
        default: // TSDU and PDU: variable length, see DataUnit
            return 0;
    }
}

#endif /* CONFIG_P25 */
