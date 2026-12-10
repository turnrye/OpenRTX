/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/ClockRecovery.hpp"

using namespace Modem;

ClockRecovery::ClockRecovery() : sps(1)
{
    reset();
}

ClockRecovery::~ClockRecovery()
{
}

void ClockRecovery::init(const size_t samplesPerSymbol)
{
    sps = samplesPerSymbol;
    reset();
}

void ClockRecovery::reset()
{
    energy.fill(0);
    curIdx = 0;
    numSamples = 0;
    prevSample = 0;
    sp = 0;
}

void ClockRecovery::update()
{
    if (numSamples == 0)
        return;

    uint8_t index = 0;
    bool positive = false;

    for (size_t i = 0; i < sps; i++) {
        int32_t phase = energy[i];

        if ((positive == false) && (phase > 0)) {
            positive = true;
        } else if (positive && (phase < 0)) {
            index = i;
            break;
        }
    }

    if (index == 0)
        sp = sps - 1;
    else
        sp = index - 1;

    energy.fill(0);
    numSamples = 0;
}
