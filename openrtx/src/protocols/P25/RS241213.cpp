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

#include "protocols/P25/RS241213.h"
#include "protocols/P25/ReedSolomon.hpp"

#include <cassert>
#include <cstddef>

using namespace P25;

static constexpr size_t CODE_N = 24; ///< Hex bits of a codeword
static constexpr size_t CODE_K = 12; ///< Hex bits of the link control

CRS241213::CRS241213()
{
}

CRS241213::~CRS241213()
{
}

bool CRS241213::decode(unsigned char *data)
{
    assert(data != NULL);

    uint8_t hex[CODE_N];
    ReedSolomon::toHexBits(data, hex, CODE_N);
    if (ReedSolomon::decode(hex, CODE_N, CODE_K) == false)
        return false;

    ReedSolomon::fromHexBits(hex, data, CODE_K);
    return true;
}

void CRS241213::encode(unsigned char *data)
{
    assert(data != NULL);

    uint8_t hex[CODE_N];
    ReedSolomon::toHexBits(data, hex, CODE_K);
    ReedSolomon::encode(hex, CODE_N, CODE_K);
    ReedSolomon::fromHexBits(hex, data, CODE_N);
}
