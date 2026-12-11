/*
 *   Copyright (C) 2015,2016 by Jonathan Naylor G4KLX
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

#ifndef Hamming_H
#define Hamming_H

/**
 * The P25 Hamming codes over arrays of one bool per bit, data bits first:
 * the core Hamming code with the P25 parity equations (TIA-102.BAAA-B).
 */
class CHamming
{
public:
    /**
     * Encode a (15,11,3) codeword, the IMBE voice and the link control
     * words: fill d[11] to d[14] from d[0] to d[10].
     */
    static void encode15113_1(bool *d);

    /**
     * Correct a single error in a (15,11,3) codeword.
     *
     * @return true if a bit was corrected.
     */
    static bool decode15113_1(bool *d);

    /**
     * Correct a (15,11,3) codeword with erasures: the first two positions
     * marked are tried, alone and together, as the error, before a single
     * error anywhere. NULL marks none.
     *
     * @return true if bits were corrected.
     */
    static bool decode15113_1(bool *d, const bool *erasure);

    /**
     * Encode a (10,6,3) codeword, the link control and encryption sync
     * hexbits: fill d[6] to d[9] from d[0] to d[5].
     */
    static void encode1063(bool *d);

    /**
     * Correct a single error in a (10,6,3) codeword.
     *
     * @return true if a bit was corrected.
     */
    static bool decode1063(bool *d);

    /**
     * Correct a (10,6,3) codeword with erasures, as decode15113_1() does.
     *
     * @return true if bits were corrected.
     */
    static bool decode1063(bool *d, const bool *erasure);
};

#endif
