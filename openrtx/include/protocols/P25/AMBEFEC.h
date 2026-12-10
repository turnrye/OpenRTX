/*
 *   Copyright (C) 2010,2014,2016 by Jonathan Naylor G4KLX
 *
 *   SPDX-License-Identifier: GPL-2.0-or-later
 *
 *   This program is free software; you can redistribute it and/or modify
 *   it under the terms of the GNU General Public License as published by
 *   the Free Software Foundation; either version 2 of the License, or
 *   (at your option) any later version.
 *
 *   This program is distributed in the hope that it will be useful,
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *   GNU General Public License for more details.
 *
 *   You should have received a copy of the GNU General Public License
 *   along with this program; if not, write to the Free Software
 *   Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

#if !defined(AMBEFEC_H)
#define AMBEFEC_H

#include <stddef.h>
#include <stdint.h>

/**
 * Interleaving of the 144-bit FEC-coded IMBE frame: entry i is the position
 * on air of bit i of the coded frame. Shared with CP25Audio.
 */
extern const uint8_t IMBE_INTERLEAVE[144U];

class CAMBEFEC
{
public:
    CAMBEFEC();
    ~CAMBEFEC();

    unsigned int regenerateDMR(unsigned char *bytes) const;

    unsigned int regenerateDStar(unsigned char *bytes) const;

    unsigned int regenerateYSFDN(unsigned char *bytes) const;

    /**
     * Repair one 144-bit IMBE half-frame (Golay + Hamming + whitening).
     *
     * @param bytes: the half-frame, repaired in place.
     * @param soft:  optional per-bit reliabilities (0..255, 255 = fully
     *               confident, one byte per bit of this half-frame, taken
     *               before de-interleaving). Bits below the erasure
     *               threshold are declared unknown and handed to the
     *               erasure-capable Golay decoders, which recover cases the
     *               error-only decoder misses. NULL keeps the historical
     *               behaviour exactly.
     * @param codewordErrors: optional, IMBE_CODEWORDS entries: the bits
     *               corrected in each codeword, c0 first (the error
     *               measures of TIA-102.BABA-A 7.6).
     * @return the bits corrected in the whole half-frame.
     */
    unsigned int regenerateIMBE(unsigned char *bytes,
                                const uint8_t *soft = NULL,
                                uint8_t *codewordErrors = NULL) const;

    /// FEC codewords of an IMBE frame: Golay(23,12) x4, Hamming(15,11) x3.
    static constexpr size_t IMBE_CODEWORDS = 7;

private:
    unsigned int regenerate(unsigned int &a, unsigned int &b, unsigned int &c,
                            bool b23) const;
};

#endif
