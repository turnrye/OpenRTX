/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * SPDX-FileCopyrightText: Copyright 2026 Lieven AI5US
 * SPDX-FileCopyrightText: Copyright 2009-2020 Jonathan Naylor G4KLX
 * SPDX-FileCopyrightText: Copyright 2017 Andy Uribe CA6JAU
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * After Lieven AI5US's header coder (github.com/AI5US/OpenRTX, branch
 * dstar), a port of the header FEC of the MMDVM firmware's DStarTX.cpp and
 * DStarRX.cpp (GPL-2.0-or-later). The permutation is computed rather than
 * stored as MMDVM's 1320-byte table; it equals INTERLEAVE_TABLE_RX.
 */

#include "protocols/DSTAR/HeaderFec.hpp"

using namespace DStar;

/// Columns of the interleaver.
static constexpr size_t COLUMNS = 24;

/// Columns holding one bit more than the others.
static constexpr size_t LONG_COLUMNS = 12;

/// Bits of a long column.
static constexpr size_t LONG_ROWS = 28;

static_assert((LONG_COLUMNS * LONG_ROWS)
                      + ((COLUMNS - LONG_COLUMNS) * (LONG_ROWS - 1))
                  == HEADER_CODED_BITS,
              "The interleaver does not hold the coded header");

constexpr size_t HeaderFec::STEPS;

size_t HeaderFec::interleave(const size_t i)
{
    size_t column;
    size_t row;

    if (i < (LONG_COLUMNS * LONG_ROWS)) {
        column = i / LONG_ROWS;
        row = i % LONG_ROWS;
    } else {
        const size_t j = i - (LONG_COLUMNS * LONG_ROWS);
        column = LONG_COLUMNS + (j / (LONG_ROWS - 1));
        row = j % (LONG_ROWS - 1);
    }

    return column + (COLUMNS * row);
}
