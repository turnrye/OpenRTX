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
    /**
     * Position in the coder output of each dibit as sent: the coder output
     * is read out in four groups of dibit pairs, pairs 0, 4, 8 ... first,
     * then 1, 5, 9 ..., then 2, 6 ... and 3, 7 ... (table B.7).
     *
     * @param index: index of the dibit as sent.
     * @return index of the dibit at the coder output.
     */
    static size_t deinterleave(const size_t index);

    /**
     * Get the four bits a constellation point is sent as, its two dibits.
     *
     * @param point: the point, 0 to 15.
     * @return the dibits, the first in bits 3 and 2.
     */
    static uint8_t pointBits(const uint8_t point);

    static constexpr size_t STATES = 8;   ///< States of the coder.
    static constexpr size_t POINTS = 49;  ///< Constellation points sent.
    static constexpr size_t DIBITS = 98;  ///< Dibits sent.
    static constexpr size_t COLUMNS = 13; ///< Columns of the interleaver.

    /*
     * State transition table B.8: for each coder state, the last input
     * tribit, and each input tribit, the constellation point sent.
     */
    static constexpr uint8_t OUTPUT[STATES][STATES] = {
        { 0, 8, 4, 12, 2, 10, 6, 14 }, { 4, 12, 2, 10, 6, 14, 0, 8 },
        { 1, 9, 5, 13, 3, 11, 7, 15 }, { 5, 13, 3, 11, 7, 15, 1, 9 },
        { 3, 11, 7, 15, 1, 9, 5, 13 }, { 7, 15, 1, 9, 5, 13, 3, 11 },
        { 2, 10, 6, 14, 0, 8, 4, 12 }, { 6, 14, 0, 8, 4, 12, 2, 10 },
    };

    /*
     * Constellation to dibit pair mapping, table B.9: the two symbols of
     * each point, as dibits, +3 being 01, +1 00, -1 10 and -3 11.
     */
    static constexpr uint8_t POINT_BITS[16] = {
        0x2, 0xA, 0x7, 0xF, 0xE, 0x6, 0xB, 0x3,
        0xD, 0x5, 0x8, 0x0, 0x1, 0x9, 0x4, 0xC,
    };
};

} // namespace DMR

#endif // DMR_TRELLIS_H
