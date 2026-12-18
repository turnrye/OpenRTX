/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_TRELLIS_H
#define DMR_TRELLIS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "core/trellis.hpp"
#include <cstddef>
#include <cstdint>

namespace DMR
{

/**
 * The rate 3/4 trellis code of the DMR rate 3/4 data blocks, ETSI TS 102
 * 361-1 B.2.2 (V2.5.1, pages 128-130), the code P25 calls its rate 3/4
 * trellis: eighteen octets, 48 tribits and a flush tribit, go through an
 * eight-state coder to 49 constellation points, sent as 98 interleaved
 * dibits in the information fields of a burst, its bits 0 to 97 and 166 to
 * 263. A DMR chip such as the HR_C6000 does it in silicon.
 */
class Trellis
{
public:
    /**
     * Encode a block into the information fields of a burst, leaving its
     * other bits as they are.
     *
     * @param in: DATA_BYTES octets.
     * @param burst: the burst, BURST_BYTES octets.
     */
    static void encode(const uint8_t *in, uint8_t *burst);

    /**
     * Decode a block with a hard-decision Viterbi decoder. Errors beyond the
     * reach of the code give wrong octets: the block's CRC-9 or the packet's
     * message CRC tells them.
     *
     * @param burst: the burst, BURST_BYTES octets.
     * @param out: DATA_BYTES octets.
     * @return number of bits that differ from the closest code word.
     */
    static int decode(const uint8_t *burst, uint8_t *out);

    static constexpr size_t DATA_BYTES = 18; ///< Octets in a block.

private:
    /*
     * The state transition table B.8, for each coder state, the last input
     * tribit, and each input tribit, with its constellation point mapped
     * onto its two dibits by table B.9 (+3 being 01, +1 00, -1 10 and -3 11),
     * the first dibit in bits 3 and 2.
     */
    static constexpr uint8_t TRANSITIONS[8][8] = {
        { 0x2, 0xD, 0xE, 0x1, 0x7, 0x8, 0xB, 0x4 },
        { 0xE, 0x1, 0x7, 0x8, 0xB, 0x4, 0x2, 0xD },
        { 0xA, 0x5, 0x6, 0x9, 0xF, 0x0, 0x3, 0xC },
        { 0x6, 0x9, 0xF, 0x0, 0x3, 0xC, 0xA, 0x5 },
        { 0xF, 0x0, 0x3, 0xC, 0xA, 0x5, 0x6, 0x9 },
        { 0x3, 0xC, 0xA, 0x5, 0x6, 0x9, 0xF, 0x0 },
        { 0x7, 0x8, 0xB, 0x4, 0x2, 0xD, 0xE, 0x1 },
        { 0xB, 0x4, 0x2, 0xD, 0xE, 0x1, 0x7, 0x8 },
    };

    static const TrellisCode<8> CODE; ///< The code over TRANSITIONS.
};

} // namespace DMR

#endif // DMR_TRELLIS_H
