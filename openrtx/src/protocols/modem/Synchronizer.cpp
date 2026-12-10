/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/Synchronizer.hpp"
#include "protocols/modem/Interpolation.hpp"
#include <cstdlib>

using namespace Modem;

Synchronizer::Synchronizer() :
    syncword(nullptr), sps(1), triggered(false), sampIndex(0)
{
    values.fill(0);
    history.fill(0);
}

Synchronizer::~Synchronizer()
{
}

void Synchronizer::init(const int8_t *syncword, const size_t samplesPerSymbol)
{
    this->syncword = syncword;
    sps = samplesPerSymbol;
    reset();
}

void Synchronizer::reset()
{
    values.fill(0);
    history.fill(0);
    triggered = false;
    sampIndex = 0;
}

int8_t Synchronizer::update(const Correlator &correlator, const int32_t posTh,
                            const int32_t negTh)
{
    int8_t sign = 0;
    int32_t corr = correlator.convolve(syncword);
    bool trigger = (corr > posTh) || (corr < negTh);
    size_t phase = correlator.sampleIndex();

    history[phase] = corr;

    if (trigger) {
        if (triggered == false) {
            values.fill(0);
            triggered = true;
        }

        values[phase] = corr;
        return 0;
    }

    if (triggered == false)
        return 0;

    // Calculate the sampling index on the falling edge.
    triggered = false;
    sampIndex = 0;

    int32_t peak = corr;
    for (size_t i = 0; i < sps; i++) {
        if (std::abs(values[i]) > std::abs(peak)) {
            peak = values[i];
            sampIndex = i;
        }
    }

    if (peak >= 0)
        sign = 1;
    else
        sign = -1;

    return sign;
}

float Synchronizer::fractionalOffset() const
{
    int32_t a = history[(sampIndex + sps - 1) % sps];
    int32_t b = history[sampIndex];
    int32_t c = history[(sampIndex + 1) % sps];
    return parabolicPeakOffset(a, b, c);
}
