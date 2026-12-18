/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 * SPDX-FileCopyrightText: Copyright 2009-2020 Jonathan Naylor G4KLX
 * SPDX-FileCopyrightText: Copyright 2017 Andy Uribe CA6JAU
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_HEADER_FEC_H
#define DSTAR_HEADER_FEC_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include "protocols/DSTAR/Constants.hpp"
#include <cstddef>
#include <cstdint>

namespace DStar
{

/**
 * The radio header's protection (appendix 2): a rate 1/2, K = 3
 * convolutional code with generators 7 and 5, the G1 bit first, over the
 * header's 328 bits and two zero tail bits; then a 24 column block
 * interleaver and the x^7 + x^4 + 1 scrambler from all ones. The FrameEncoder
 * and FrameDecoder share it.
 */
class HeaderFec
{
public:
    /// Input bits of the code: the header and two tail bits.
    static constexpr size_t STEPS = (HEADER_SIZE * 8) + 2;

    /**
     * Get the coded bit sent as an air bit (MMDVM's INTERLEAVE_TABLE_RX):
     * the coded bits are written row by row into 24 columns and read column
     * by column, the first 12 columns 28 bits long and the others 27.
     *
     * @param i: air bit, 0 to HEADER_CODED_BITS - 1.
     * @return the coded bit, 0 to HEADER_CODED_BITS - 1.
     */
    static size_t interleave(const size_t i);

    /**
     * The scrambler sequence, a bit at a time from the first: s[k] =
     * s[k - 7] XOR s[k - 4], from all ones. It is also the slow data
     * whitening (appendix 1.1).
     */
    class Scrambler
    {
    public:
        /**
         * Constructor, at the start of the sequence.
         */
        Scrambler() : reg(0x7F)
        {
        }

        /**
         * Get the next bit of the sequence.
         *
         * @return the bit, 0 or 1.
         */
        uint8_t next()
        {
            const uint8_t bit = ((reg >> 6) ^ (reg >> 3)) & 1u;
            reg = static_cast<uint8_t>(((reg << 1) | bit) & 0x7F);
            return bit;
        }

    private:
        uint8_t reg; ///< Last seven bits, the newest in bit 0.
    };
};

} /* DStar */

#endif /* DSTAR_HEADER_FEC_H */
