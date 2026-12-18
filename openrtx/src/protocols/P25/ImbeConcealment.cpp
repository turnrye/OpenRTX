/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/P25/ImbeConcealment.hpp"

using namespace P25;

// Out-of-class definitions of the odr-used constants (C++14).
constexpr size_t ImbeConcealment::CODEWORDS;
constexpr size_t ImbeConcealment::FRAME_BYTES;
constexpr uint8_t ImbeConcealment::MAX_REPEATS;
constexpr uint32_t ImbeConcealment::RATE_ONE;

static constexpr unsigned int RATE_SHIFT = 16;
static constexpr unsigned int PITCH_LSB_BYTE = 10;
static constexpr uint8_t PITCH_MSB_MASK = 0xFC;
static constexpr uint8_t PITCH_LSB_MASK = 0x03;

ImbeConcealment::ImbeConcealment()
{
    reset();
}

ImbeConcealment::~ImbeConcealment()
{
}

void ImbeConcealment::reset()
{
    rate = 0;
    repeatCount = 0;
    havePrevious = false;
}

ImbeConcealment::Action ImbeConcealment::update(const uint8_t *frame,
                                                const uint8_t *errors)
{
    uint32_t total = 0;
    for (size_t i = 0; i < CODEWORDS; i++)
        total += errors[i];

    // BABA-A 7.6: e_R = 0.95 e_R + 0.000365 e_T, in units of RATE_ONE.
    // Truncating the decay lets the rate return to zero on a clean
    // channel.
    const uint64_t decayed = static_cast<uint64_t>(rate) * RATE_DECAY;
    rate = static_cast<uint32_t>(decayed >> RATE_SHIFT)
         + (RATE_PER_BIT * total);

    // BABA-A 7.7: e_T >= 10 + 40 e_R, scaled by RATE_ONE.
    const uint32_t threshold = (REPEAT_BASE * RATE_ONE) + (REPEAT_SLOPE * rate);
    const bool tooManyErrors = (errors[0] >= REPEAT_E0)
                            && ((total * RATE_ONE) >= threshold);
    const bool badPitch = pitchCode(frame) > PITCH_MAX;

    Action action;
    if (rate > MUTE_RATE)
        action = Action::MUTE;
    else if ((tooManyErrors == false) && (badPitch == false))
        action = Action::PLAY;
    else if (havePrevious && (repeatCount < MAX_REPEATS))
        action = Action::REPEAT;
    else
        action = Action::MUTE;

    switch (action) {
        case Action::PLAY:
            repeatCount = 0;
            havePrevious = true;
            break;

        case Action::REPEAT:
            repeatCount += 1;
            break;

        case Action::MUTE:
            // What was played before the mute is stale once it ends.
            if (repeatCount < UINT8_MAX)
                repeatCount += 1;
            havePrevious = false;
            break;
    }

    return action;
}

uint8_t ImbeConcealment::pitchCode(const uint8_t *frame)
{
    // b0 bits 7-2 are u0 bits 11-6, the first six bits of the frame; b0
    // bits 1-0 are frame bits 85 and 86.
    const uint8_t msb = frame[0] & PITCH_MSB_MASK;
    const uint8_t lsb = (frame[PITCH_LSB_BYTE] >> 1) & PITCH_LSB_MASK;

    return msb | lsb;
}
