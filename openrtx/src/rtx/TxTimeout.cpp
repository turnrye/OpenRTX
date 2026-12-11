/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rtx/TxTimeout.hpp"

TxTimeout::TxTimeout() : start(0), timing(false), timedOut(false)
{
}

TxTimeout::~TxTimeout()
{
}

bool TxTimeout::update(const long long now, const bool ptt,
                       const bool transmitting, const uint32_t limit)
{
    // A release ends the timing and lets the next press transmit
    if (ptt == false) {
        timing = false;
        timedOut = false;
        return false;
    }

    if (timedOut)
        return false;

    // Timed from the start of the transmission, not from the press
    if (timing == false) {
        if (transmitting == false)
            return false;

        timing = true;
        start = now;
    }

    if ((limit == 0) || ((now - start) < limit))
        return false;

    timedOut = true;
    return true;
}

uint32_t TxTimeout::remaining(const long long now, const uint32_t limit) const
{
    if ((timing == false) || timedOut || (limit == 0))
        return 0;

    const long long elapsed = now - start;
    if (elapsed >= limit)
        return 0;

    return static_cast<uint32_t>(limit - elapsed);
}
