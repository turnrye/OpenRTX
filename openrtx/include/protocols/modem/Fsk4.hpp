/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_FSK4_H
#define MODEM_FSK4_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstdint>

namespace Modem
{

/**
 * Encode a byte in four 4FSK symbols, most significant dibit first, with the
 * map M17, P25, DMR and the other 4FSK modes share: 01 is +3, 00 is +1, 10
 * is -1 and 11 is -3. A positive symbol is a deviation above the carrier;
 * turning the baseband over for a radio's hardware is the modulator's job.
 *
 * @param value: byte to encode.
 * @return the four symbols, in the order they go out.
 */
inline std::array<int8_t, 4> byteToSymbols(uint8_t value)
{
    static constexpr int8_t LUT[] = { +1, +3, -1, -3 };
    std::array<int8_t, 4> symbols;

    symbols[3] = LUT[value & 0x03];
    value >>= 2;
    symbols[2] = LUT[value & 0x03];
    value >>= 2;
    symbols[1] = LUT[value & 0x03];
    value >>= 2;
    symbols[0] = LUT[value & 0x03];

    return symbols;
}

} /* Modem */

#endif /* MODEM_FSK4_H */
