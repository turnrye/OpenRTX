/*
 *   Copyright (C) 2010,2016 by Jonathan Naylor G4KLX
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

#ifndef Golay24128_H
#define Golay24128_H

class CGolay24128
{
public:
    static unsigned int encode23127(unsigned int data);
    static unsigned int encode24128(unsigned int data);

    static unsigned int decode23127(unsigned int code);

    /**
     * Erasure-assisted (23,12) Golay decode.
     *
     * Bits marked in the erasure mask are treated as "known unreliable":
     * the decoder searches for the unique combination of them that yields a
     * valid codeword. Two distinct codewords cannot agree outside a set of
     * at most six positions (minimum distance 7), so for up to six erasures
     * a match, if any, is the exact transmitted codeword - not a guess.
     * Residual errors outside the mask are NOT corrected in this path.
     *
     * @param code:        received 23-bit word (bits 22..0).
     * @param erasureMask: bit set = position to be resolved, same bit
     *                     numbering as code.
     * @param ok:          optional; true when the result is an exact
     *                     erasure match (or already a codeword), false when
     *                     the decoder fell back to the error-only path and
     *                     the result may be garbage.
     * @return 12-bit message, as decode23127().
     */
    static unsigned int decode23127(unsigned int code, unsigned int erasureMask,
                                    bool *ok = nullptr);
    static unsigned int decode24128(unsigned int code);
    static unsigned int decode24128(unsigned char *bytes);
};

#endif
