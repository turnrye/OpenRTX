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

class CHamming
{
public:
    static void encode15113_1(bool *d);
    static bool decode15113_1(bool *d);
    /**
     * Erasure-assisted (15,11,3) decode. erasure marks at most two
     * positions as unknown; the syndrome is first matched against their
     * single/pair column combinations (a provably exact correction when
     * the true errors lie inside that set), then falls back to the plain
     * error-only correction. NULL erasure is the historical behaviour.
     */
    static bool decode15113_1(bool *d, const bool *erasure);

    static void encode15113_2(bool *d);
    static bool decode15113_2(bool *d);

    static void encode1393(bool *d);
    static bool decode1393(bool *d);

    static void encode1063(bool *d);
    static bool decode1063(bool *d);
    /**
     * Erasure-assisted (10,6,3) decode; same contract as the (15,11,3)
     * erasure overload, at most two marked positions.
     */
    static bool decode1063(bool *d, const bool *erasure);

    static void encode16114(bool *d);
    static bool decode16114(bool *d);

    static void encode17123(bool *d);
    static bool decode17123(bool *d);
};

#endif
