/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DSTAR/VoiceGate.hpp"

using namespace DStar;

VoiceGate::VoiceGate()
{
    reset();
}

VoiceGate::~VoiceGate()
{
}

void VoiceGate::reset()
{
    silent = HOLD_FRAMES;
    clean = 0;
    playing = false;
}

VoiceGate::Action VoiceGate::update(const uint8_t bitErrors)
{
    if (playing && (bitErrors <= PLAY_ERRORS)) {
        silent = 0;
        return Action::PLAY;
    }

    if (bitErrors <= RESUME_ERRORS)
        clean += 1;
    else
        clean = 0;

    // Within the hold one clean frame resumes, once stopped a few in a row
    const uint8_t needed = (silent < HOLD_FRAMES) ? 1 : RESUME_FRAMES;
    if (clean >= needed) {
        playing = true;
        silent = 0;
        return Action::PLAY;
    }

    playing = false;
    if (silent >= HOLD_FRAMES)
        return Action::STOP;

    silent += 1;
    return Action::CONCEAL;
}
