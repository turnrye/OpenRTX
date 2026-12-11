/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/GardnerTed.hpp"

using namespace Modem;

GardnerTed::GardnerTed(const float gain) : gain(gain)
{
}

GardnerTed::~GardnerTed()
{
}

float GardnerTed::error(const float symbol, const float middle,
                        const float previous, const float zero,
                        const float outer)
{
    if (outer <= 0.0f)
        return 0.0f;

    const float swing = symbol - previous;
    float e = (swing * (middle - zero)) / (outer * outer);

    if (e > 1.0f)
        e = 1.0f;
    if (e < -1.0f)
        e = -1.0f;

    return e;
}

float GardnerTed::correction(const float symbol, const float middle,
                             const float previous, const float zero,
                             const float outer) const
{
    return gain * error(symbol, middle, previous, zero, outer);
}
