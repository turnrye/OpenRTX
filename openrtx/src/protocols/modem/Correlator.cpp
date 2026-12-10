/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/Correlator.hpp"
#include "core/dsp_kernels.h"
#include <cstring>

using namespace Modem;

Correlator::Correlator() :
    samples(nullptr), length(0), symbols(0), sps(1), prevIdx(0), prevPhase(0)
{
}

Correlator::~Correlator()
{
}

void Correlator::init(int16_t *storage, const size_t symbols,
                      const size_t samplesPerSymbol)
{
    samples = storage;
    this->symbols = symbols;
    sps = samplesPerSymbol;
    length = symbols * samplesPerSymbol;
    reset();
}

void Correlator::reset()
{
    memset(samples, 0x00, length * sizeof(int16_t));
    // The next sample goes at index 0, phase 0.
    prevIdx = length - 1;
    prevPhase = sps - 1;
}

int32_t Correlator::convolve(const int8_t *syncword) const
{
    return dspKernels.correlateS16(samples, length, prevIdx + sps, sps,
                                   syncword, symbols);
}

std::pair<int32_t, int32_t>
Correlator::maxDeviation(const uint8_t samplePoint) const
{
    int32_t maxSum = 0;
    int32_t minSum = 0;
    int32_t maxCnt = 0;
    int32_t minCnt = 0;

    for (size_t i = 0; i < length; i++) {
        if (((prevIdx + i) % sps) == samplePoint) {
            int16_t sample = samples[(prevIdx + i) % length];
            if (sample > 0) {
                maxSum += sample;
                maxCnt += 1;
            }

            if (sample < 0) {
                minSum += sample;
                minCnt += 1;
            }
        }
    }

    if ((maxCnt == 0) || (minCnt == 0))
        return std::make_pair(0, 0);

    return std::make_pair(maxSum / maxCnt, minSum / minCnt);
}
