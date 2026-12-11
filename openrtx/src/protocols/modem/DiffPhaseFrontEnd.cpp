/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/modem/DiffPhaseFrontEnd.hpp"

using namespace Modem;

constexpr size_t DiffPhaseFrontEnd::INTERPOLATION;
constexpr unsigned DiffPhaseFrontEnd::PHASE_SHIFT;
constexpr size_t DiffPhaseFrontEnd::PHASE_TAPS;
constexpr size_t DiffPhaseFrontEnd::CENTRE;

/* The taps of the first fractional phase; the second is its mirror */
const std::array<int16_t, DiffPhaseFrontEnd::PHASE_TAPS>
    DiffPhaseFrontEnd::FRACTION_TAPS = {
        -50,   125,   -251, 445,   -734, 1161, -1809, 2884, -5095, 13424,
        27048, -6514, 3425, -2102, 1346, -858, 529,   -307, 161,   -70,
    };

DiffPhaseFrontEnd::DiffPhaseFrontEnd() : histPos(0), gainQ16(0), accum(0)
{
    history.fill(0);
}

DiffPhaseFrontEnd::~DiffPhaseFrontEnd()
{
}

void DiffPhaseFrontEnd::init(const uint32_t hzPerLsbQ16,
                             const uint32_t inputRate)
{
    /*
     * One output sample of f Hz advances the phase by f / outputRate turns,
     * a turn being 2^24: the gain is 2^24 * hzPerLsb / outputRate, Q16.
     */
    uint64_t gain = static_cast<uint64_t>(hzPerLsbQ16) << 24;
    gainQ16 = static_cast<int32_t>(gain / (inputRate * INTERPOLATION));
    reset();
}

void DiffPhaseFrontEnd::reset()
{
    history.fill(0);
    histPos = 0;
    accum = 0;
}

void DiffPhaseFrontEnd::process(const int16_t *in, const size_t len,
                                int32_t *phase)
{
    for (size_t i = 0; i < len; i++) {
        history[histPos] = in[i];
        history[histPos + PHASE_TAPS] = in[i];
        histPos = (histPos + 1) % PHASE_TAPS;

        /* The oldest sample is h[0], the newest h[PHASE_TAPS - 1] */
        const int16_t *h = &history[histPos];
        int32_t early = 0;
        int32_t late = 0;
        for (size_t k = 0; k < PHASE_TAPS; k++) {
            early += FRACTION_TAPS[k] * h[PHASE_TAPS - 1 - k];
            late += FRACTION_TAPS[k] * h[k];
        }

        const int32_t out[INTERPOLATION] = {
            h[PHASE_TAPS - 1 - CENTRE],
            early >> 15,
            late >> 15,
        };
        for (size_t p = 0; p < INTERPOLATION; p++) {
            int64_t step = static_cast<int64_t>(out[p]) * gainQ16;
            accum += static_cast<uint32_t>(step >> 16);
            *phase++ = static_cast<int32_t>(accum);
        }
    }
}
