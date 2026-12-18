/*
*   Copyright (C) 2016 by Jonathan Naylor G4KLX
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

#if !defined(P25Audio_H)
#define P25Audio_H

#include "AMBEFEC.h"

class CP25Audio
{
public:
    CP25Audio();
    ~CP25Audio();

    /**
     * Descramble, FEC-repair and re-embed the IMBE fields of an LDU.
     *
     * @param data: the LDU audio block, repaired in place.
     * @param soft: optional per-bit reliabilities of the LDU (one byte per
     *              bit, demodulator order); forwarded to the IMBE FEC.
     *              NULL keeps the historical behaviour exactly.
     * @param errors: optional, one entry per IMBE frame of the LDU: the
     *                bits the FEC corrected in each codeword of the frame.
     * @return the bits corrected in the whole LDU.
     */
    unsigned int process(unsigned char *data, const uint8_t *soft = NULL,
                         uint8_t (*errors)[CAMBEFEC::IMBE_CODEWORDS] = NULL);

    void encode(unsigned char *data, const unsigned char *imbe, unsigned int n);

    void decode(const unsigned char *data, unsigned char *imbe, unsigned int n);

    static constexpr size_t IMBE_FRAMES = 9; ///< IMBE frames in an LDU.

private:
    CAMBEFEC m_fec;
};

#endif
