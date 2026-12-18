/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_INTERPOLATION_H
#define MODEM_INTERPOLATION_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>

namespace Modem
{

/**
 * Offset of the apex of the parabola through three equally spaced points
 * (a, b, c) relative to the middle one, in sample units. Returns zero when
 * the points do not describe a peak.
 */
static inline float parabolicPeakOffset(const int32_t a, const int32_t b,
                                        const int32_t c)
{
    float denom = static_cast<float>(a) - 2.0f * static_cast<float>(b)
                + static_cast<float>(c);
    if (denom >= 0.0f)
        return 0.0f;

    float mu = 0.5f * (static_cast<float>(a) - static_cast<float>(c)) / denom;
    if (mu > 0.5f)
        mu = 0.5f;
    if (mu < -0.5f)
        mu = -0.5f;
    return mu;
}

/**
 * Four-point Lagrange (cubic) interpolation of equally spaced samples
 * s[0..3] at fractional position f in [0, 1) between s[1] and s[2].
 */
static inline float cubicInterpolate(const int16_t s[4], const float f)
{
    float l0 = -f * (f - 1.0f) * (f - 2.0f) / 6.0f;
    float l1 = (f + 1.0f) * (f - 1.0f) * (f - 2.0f) / 2.0f;
    float l2 = -(f + 1.0f) * f * (f - 2.0f) / 2.0f;
    float l3 = (f + 1.0f) * f * (f - 1.0f) / 6.0f;
    return s[0] * l0 + s[1] * l1 + s[2] * l2 + s[3] * l3;
}

} /* Modem */

#endif /* MODEM_INTERPOLATION_H */
