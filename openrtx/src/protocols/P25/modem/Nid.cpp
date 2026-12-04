/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/modem/Nid.hpp"
#include "hwconfig.h"

#ifdef CONFIG_P25

#include <cstring>

using namespace P25;

namespace
{

/*
 * BCH(63,16): GF(2^6) built on the primitive polynomial x^6 + x^5 + 1, the
 * generator polynomial has roots alpha^1 .. alpha^22 (t = 11). Codeword
 * polynomial c(x) = x^47 i(x) + b(x), with the 16 information bits as the
 * coefficients of degrees 47 .. 62 and the parity bits as degrees 0 .. 46.
 * In the transmitted 64-bit NID, bit n (MSB first) is: n < 16 the
 * coefficient of x^(47 + n); 16 <= n < 63 the coefficient of x^(n - 16);
 * n = 63 the parity bit.
 */
constexpr unsigned N = 63;
constexpr unsigned K = 16;
constexpr unsigned T = 11;
constexpr unsigned FIELD_POLY = 0x61; // x^6 + x^5 + 1

// g(x) coefficients, bit i = coefficient of x^i (degree 47), the LCM of the
// minimal polynomials of alpha^1 .. alpha^22 over the field above.
constexpr uint64_t GENERATOR = 0xD4DCBBD0C9B3ULL;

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

struct Field {
    uint8_t exp[126];
    uint8_t log[64];

    Field()
    {
        unsigned x = 1;
        for (unsigned i = 0; i < 63; i++) {
            exp[i] = exp[i + 63] = static_cast<uint8_t>(x);
            log[x] = static_cast<uint8_t>(i);
            x <<= 1;
            if (x & 0x40)
                x ^= FIELD_POLY;
        }
        log[0] = 0;
    }

    uint8_t mul(const uint8_t a, const uint8_t b) const
    {
        if ((a == 0) || (b == 0))
            return 0;
        return exp[log[a] + log[b]];
    }

    uint8_t inv(const uint8_t a) const
    {
        return exp[63 - log[a]];
    }
};

const Field &field()
{
    static const Field f;
    return f;
}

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
    uint64_t info = (static_cast<uint64_t>(nac & 0x0FFF) << 4) | (duid & 0x0F);

    // Information word: bit n of the 16-bit word (MSB first) is NID bit n,
    // the coefficient of x^(47 + n).
    uint64_t poly = 0;
    for (unsigned n = 0; n < K; n++) {
        if ((info >> (15 - n)) & 1)
            poly |= 1ULL << (47 + n);
    }

    // Remainder of x^47 i(x) modulo g(x)
    uint64_t rem = poly;
    for (int degree = 62; degree >= 47; degree--) {
        if ((rem >> degree) & 1)
            rem ^= GENERATOR << (degree - 47);
    }

    uint64_t code = poly | rem;

    memset(out, 0x00, BYTES);
    for (unsigned degree = 0; degree < N; degree++) {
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
    const Field &gf = field();

    // Received polynomial coefficients
    uint8_t recd[N];
    for (unsigned degree = 0; degree < N; degree++)
        recd[degree] = getBit(in, bitOfDegree(degree)) ? 1 : 0;

    // Syndromes S_1 .. S_2t
    uint8_t synd[2 * T + 1];
    bool allZero = true;
    for (unsigned i = 1; i <= 2 * T; i++) {
        uint8_t s = 0;
        for (unsigned j = 0; j < N; j++) {
            if (recd[j])
                s ^= gf.exp[(i * j) % 63];
        }
        synd[i] = s;
        if (s != 0)
            allZero = false;
    }

    if (allZero == false) {
        // Berlekamp-Massey: error locator sigma(x), degree <= t
        uint8_t sigma[2 * T + 2] = { 1 };
        uint8_t prev[2 * T + 2] = { 1 };
        uint8_t temp[2 * T + 2];
        unsigned L = 0;
        unsigned m = 1;
        uint8_t b = 1;

        for (unsigned n = 0; n < 2 * T; n++) {
            uint8_t d = synd[n + 1];
            for (unsigned i = 1; i <= L; i++)
                d ^= gf.mul(sigma[i], synd[n + 1 - i]);

            if (d == 0) {
                m += 1;
                continue;
            }

            uint8_t coef = gf.mul(d, gf.inv(b));
            for (unsigned i = 0; i < 2 * T + 2; i++)
                temp[i] = sigma[i];
            for (unsigned i = 0; i + m < 2 * T + 2; i++)
                sigma[i + m] ^= gf.mul(coef, prev[i]);

            if (2 * L <= n) {
                L = n + 1 - L;
                for (unsigned i = 0; i < 2 * T + 2; i++)
                    prev[i] = temp[i];
                b = d;
                m = 1;
            } else {
                m += 1;
            }
        }

        if (L > T)
            return false;

        // Chien search: sigma(alpha^-j) == 0 marks an error at position j
        unsigned found = 0;
        for (unsigned j = 0; j < N; j++) {
            uint8_t value = 0;
            for (unsigned i = 0; i <= L; i++) {
                if (sigma[i] != 0)
                    value ^= gf.exp[(gf.log[sigma[i]] + i * (63 - j)) % 63];
            }

            if (value == 0) {
                recd[j] ^= 1;
                found += 1;
            }
        }

        if (found != L)
            return false;
    }

    // Information bit n is the coefficient of x^(47 + n)
    uint16_t info = 0;
    for (unsigned n = 0; n < K; n++)
        info = (info << 1) | recd[47 + n];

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
