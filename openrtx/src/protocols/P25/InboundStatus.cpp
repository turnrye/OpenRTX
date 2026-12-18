/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/InboundStatus.hpp"
#include "protocols/P25/P25Defines.h"

using namespace P25;

InboundStatus::InboundStatus()
{
    reset();
}

InboundStatus::~InboundStatus()
{
}

void InboundStatus::reset()
{
    busySince = 0;
    busyState = false;
}

InboundStatus::Symbol InboundStatus::symbol(const uint8_t *unit,
                                            const size_t index)
{
    const size_t pos = P25_SS0_START + (index * P25_SS_INCREMENT);
    uint8_t value = 0;
    for (size_t b = 0; b < 2; b++) {
        const size_t bit = pos + b;
        const uint8_t set = (unit[bit >> 3] >> (7 - (bit & 7))) & 1;
        value = static_cast<uint8_t>((value << 1) | set);
    }

    return static_cast<Symbol>(value);
}

void InboundStatus::fill(uint8_t *unit, const size_t bits, const Symbol value)
{
    for (size_t pos = P25_SS0_START; (pos + 2) <= bits;
         pos += P25_SS_INCREMENT) {
        for (size_t b = 0; b < 2; b++) {
            const size_t bit = pos + b;
            const uint8_t mask = static_cast<uint8_t>(0x80 >> (bit & 7));
            if ((value & (0x02 >> b)) != 0)
                unit[bit >> 3] |= mask;
            else
                unit[bit >> 3] &= static_cast<uint8_t>(~mask);
        }
    }
}

void InboundStatus::update(const uint8_t *unit, const size_t bits,
                           const uint32_t now)
{
    size_t busyCount = 0;
    size_t idleCount = 0;

    for (size_t i = 0; (P25_SS0_START + (i * P25_SS_INCREMENT) + 2) <= bits;
         i++) {
        switch (symbol(unit, i)) {
            case INBOUND_BUSY:
                busyCount++;
                break;
            case INBOUND_IDLE:
                idleCount++;
                break;
            default:
                break;
        }
    }

    if (busyCount > idleCount) {
        busyState = true;
        busySince = now;
    } else if (idleCount > busyCount) {
        busyState = false;
    }
}

bool InboundStatus::busy(const uint32_t now) const
{
    return busyState && ((now - busySince) < HOLD_MS);
}
