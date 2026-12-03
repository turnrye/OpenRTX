/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef P25_MODEM_TRELLIS_H
#define P25_MODEM_TRELLIS_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstddef>
#include <cstdint>

namespace P25
{

/**
 * The rate 1/2 trellis code of the P25 Phase 1 data blocks: the header block
 * of a packet data unit and every trunking signalling block (TIA-102.BAAA-B
 * 6.1 and 6.2, pages 37-38; TIA-102.AABB-B 5, pages 10-13). Twelve octets,
 * 48 dibits and a flush dibit, go through a four-state coder to 49
 * constellation points, sent as 98 interleaved dibits: a block of 196 bits.
 */
class Trellis
{
public:
    /**
     * Encode a block.
     *
     * @param in: DATA_BYTES octets.
     * @param out: BLOCK_BITS bits, MSB of the first byte first; the bits of
     * the last byte past them are cleared.
     */
    static void encode(const uint8_t *in, uint8_t *out);

    /**
     * Decode a block with a hard-decision Viterbi decoder: the soft one with
     * every bit at SOFT_MAX. Errors beyond the reach of the code give wrong
     * octets: check them with their CRC.
     *
     * @param in: BLOCK_BITS bits, MSB of the first byte first.
     * @param out: DATA_BYTES octets.
     */
    static void decode(const uint8_t *in, uint8_t *out);

    /**
     * Decode a block with a soft-decision Viterbi decoder: each bit of a
     * branch costs its reliability when it disagrees with the bit received
     * and its unreliability when it agrees, so a marginal bit is cheap to
     * flip and a confident one is not.
     *
     * @param in: BLOCK_BITS bits, MSB of the first byte first.
     * @param soft: BLOCK_BITS reliabilities, one per bit of in, from
     * SOFT_NONE, a bit on the slicing boundary, to SOFT_MAX, a sure bit.
     * @param out: DATA_BYTES octets.
     */
    static void decode(const uint8_t *in, const uint8_t *soft, uint8_t *out);

    static constexpr size_t DATA_BYTES = 12;  ///< Octets in a block
    static constexpr size_t BLOCK_BITS = 196; ///< Coded bits of a block
    static constexpr size_t BLOCK_BYTES = (BLOCK_BITS + 7) / 8;
    static constexpr uint8_t SOFT_NONE = 128; ///< Reliability of no information
    static constexpr uint8_t SOFT_MAX = 255;  ///< Reliability of a sure bit

private:
    /**
     * Position in the coded block of each interleaved dibit.
     *
     * @param index: index of the dibit as sent.
     * @return index of the dibit at the coder output.
     */
    static size_t deinterleave(const size_t index);

    static constexpr size_t STATES = 4;   ///< States of the coder
    static constexpr size_t POINTS = 49;  ///< Constellation points sent
    static constexpr size_t DIBITS = 98;  ///< Dibits sent
    static constexpr size_t COLUMNS = 13; ///< Columns of the interleaver

    /*
     * Transition table: for each coder state (the last input dibit) and
     * input dibit, the dibit pair sent, the constellation point already
     * mapped onto its two dibits.
     */
    static constexpr uint8_t OUTPUT[STATES][STATES] = {
        { 0x2, 0xC, 0x1, 0xF },
        { 0xE, 0x0, 0xD, 0x3 },
        { 0x9, 0x7, 0xA, 0x4 },
        { 0x5, 0xB, 0x6, 0x8 },
    };
};

} /* P25 */

#endif /* P25_MODEM_TRELLIS_H */
