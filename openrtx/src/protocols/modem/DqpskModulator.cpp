/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <cmath>

#include "protocols/modem/DqpskModulator.hpp"

using namespace Modem;

constexpr uint32_t DqpskModulator::SYMBOL_RATE;
constexpr size_t DqpskModulator::OVERSAMPLING;
constexpr size_t DqpskModulator::DELAY;
constexpr int16_t DqpskModulator::AMPLITUDE;
constexpr int8_t DqpskModulator::PHASE_STEP[4];
constexpr int8_t DqpskModulator::NO_CARRIER;

static constexpr float PI_F = 3.14159265358979f;
static constexpr unsigned Q14 = 14;

/**
 * Root raised cosine pulse.
 *
 * @param t: time in symbols from its top.
 * @param rolloff: roll-off factor.
 * @return its value, 1 - rolloff + 4 * rolloff / pi at the top.
 */
static float rootRaisedCosine(const float t, const float rolloff)
{
    static constexpr float TINY = 1e-5f;
    const float a = rolloff;

    if (fabsf(t) < TINY)
        return 1.0f - a + ((4.0f * a) / PI_F);

    if (fabsf(fabsf(t) - (1.0f / (4.0f * a))) < TINY) {
        const float x = PI_F / (4.0f * a);
        return (a / sqrtf(2.0f))
             * (((1.0f + (2.0f / PI_F)) * sinf(x))
                + ((1.0f - (2.0f / PI_F)) * cosf(x)));
    }

    const float four = 4.0f * a * t;
    const float top = sinf(PI_F * t * (1.0f - a))
                    + (four * cosf(PI_F * t * (1.0f + a)));
    return top / (PI_F * t * (1.0f - (four * four)));
}

DqpskModulator::DqpskModulator()
{
    init(1);
}

DqpskModulator::~DqpskModulator()
{
}

void DqpskModulator::init(const uint8_t decimation)
{
    const float top = rootRaisedCosine(0.0f, ROLLOFF);
    for (size_t i = 0; i < TAPS; i++) {
        float t = (static_cast<float>(i) - (TAPS / 2)) / OVERSAMPLING;
        pulse[i] = static_cast<int16_t>(
            lroundf((rootRaisedCosine(t, ROLLOFF) / top) * AMPLITUDE));
    }

    for (size_t i = 0; i < PHASES; i++)
        cosine[i] =
            static_cast<int16_t>(lroundf(cosf((PI_F * i) / 4.0f) * (1 << Q14)));

    this->decimation = decimation;
    reset();
}

void DqpskModulator::reset()
{
    history.fill(NO_CARRIER);
    newest = 0;
    phase = 0;
    skip = 0;
    lastAngle = 0.0f;
    turn = 0.0f;
}

size_t DqpskModulator::modulate(const uint8_t *bits, const size_t symbols,
                                int16_t *inPhase, int16_t *quadrature)
{
    std::array<int32_t, OVERSAMPLING> real;
    std::array<int32_t, OVERSAMPLING> imag;
    size_t out = 0;

    for (size_t k = 0; k < symbols; k++) {
        symbol((bits == nullptr) ? nullptr : &bits[2 * k], real.data(),
               imag.data());
        for (size_t p = 0; p < OVERSAMPLING; p++) {
            if (skip == 0) {
                inPhase[out] = static_cast<int16_t>(real[p]);
                quadrature[out] = static_cast<int16_t>(imag[p]);
                out++;
                skip = decimation;
            }
            skip--;
        }
    }

    return out;
}

size_t DqpskModulator::modulateFm(const uint8_t *bits, const size_t symbols,
                                  int16_t *hertz, int16_t *amplitude)
{
    static constexpr float FLOOR = 1.0f; // no angle below this amplitude
    static constexpr float LIMIT = 32767.0f;
    const float toHertz = (SYMBOL_RATE * OVERSAMPLING)
                        / (2.0f * PI_F * decimation);
    std::array<int32_t, OVERSAMPLING> real;
    std::array<int32_t, OVERSAMPLING> imag;
    size_t out = 0;

    /*
     * The frequency of a sample is the turn of the carrier since the sample
     * before, summed over the finest steps: a modulator that integrates it
     * keeps the phase of the signal even when a step exceeds half a turn.
     */
    for (size_t k = 0; k < symbols; k++) {
        symbol((bits == nullptr) ? nullptr : &bits[2 * k], real.data(),
               imag.data());
        for (size_t p = 0; p < OVERSAMPLING; p++) {
            const float re = static_cast<float>(real[p]);
            const float im = static_cast<float>(imag[p]);
            const float size = sqrtf((re * re) + (im * im));
            if (size >= FLOOR) {
                const float angle = atan2f(im, re);
                float step = angle - lastAngle;
                if (step > PI_F)
                    step -= 2.0f * PI_F;
                else if (step < -PI_F)
                    step += 2.0f * PI_F;
                turn += step;
                lastAngle = angle;
            }

            if (skip == 0) {
                // What does not fit a sample, or its rounding, goes in the
                // next one, so that the phase is never lost
                float hz = turn * toHertz;
                hz = roundf(fminf(LIMIT, fmaxf(-LIMIT, hz)));
                hertz[out] = static_cast<int16_t>(hz);
                turn -= hz / toHertz;
                if (amplitude != nullptr)
                    amplitude[out] = static_cast<int16_t>(fminf(LIMIT, size));
                out++;
                skip = decimation;
            }
            skip--;
        }
    }

    return out;
}

void DqpskModulator::symbol(const uint8_t *bits, int32_t *inPhase,
                            int32_t *quadrature)
{
    newest = (newest + 1) % SPAN;
    if (bits == nullptr) {
        history[newest] = NO_CARRIER;
    } else {
        const size_t index = ((bits[0] & 1) << 1) | (bits[1] & 1);
        phase = (phase + PHASES + PHASE_STEP[index]) % PHASES;
        history[newest] = static_cast<int8_t>(phase);
    }

    for (size_t p = 0; p < OVERSAMPLING; p++) {
        int32_t real = 0;
        int32_t imag = 0;
        for (size_t j = 0; j < SPAN; j++) {
            const int8_t value = history[(newest + SPAN - j) % SPAN];
            if (value == NO_CARRIER)
                continue;

            const int32_t tap = pulse[(j * OVERSAMPLING) + p];
            real += tap * cosine[value];
            imag += tap * cosine[(value + PHASES - 2) % PHASES];
        }
        inPhase[p] = real >> Q14;
        quadrature[p] = imag >> Q14;
    }
}
