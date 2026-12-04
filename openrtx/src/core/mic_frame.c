/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/mic_frame.h"
#include "core/utils.h"
#include "hwconfig.h"
#include <math.h>
#include <string.h>

#ifndef CONFIG_MIC_GAIN
#define CONFIG_MIC_GAIN 1
#endif

#ifndef CONFIG_MIC_OVERSAMPLE
#define CONFIG_MIC_OVERSAMPLE 1
#endif

#ifndef CONFIG_MIC_GATE_OPEN
#define CONFIG_MIC_GATE_OPEN 0
#endif

#ifndef CONFIG_MIC_GATE_CLOSE
#define CONFIG_MIC_GATE_CLOSE 0
#endif

#ifdef CONFIG_MIC_AGC
// Speech level the mic AGC aims at, in dBFS: speech settles about 3 dB under
// it, at the louder end of the range codec2 3200 and IMBE encode cleanly
#define MIC_AGC_TARGET_DB -18.0f

// The AGC's gain at the first transmission, for a target whose usual talker
// needs more than the fixed mic gain gives; later ones start where the last
// one ended
#ifndef CONFIG_MIC_AGC_START_DB
#define CONFIG_MIC_AGC_START_DB 0.0f
#endif

// One mic and one talker: the AGC is shared by every codec and kept across
// transmissions, so each one starts at the gain the last one ended on
static struct agc micAgc;
static bool micAgcReady = false;
#endif

int micFrame_init(struct micFrameState *state)
{
    memset(state, 0, sizeof(*state));
    state->openLevel = CONFIG_MIC_GATE_OPEN;
    state->closeLevel = CONFIG_MIC_GATE_CLOSE;
    state->open = true;

#ifdef CONFIG_MIC_AGC
    // A new transmission: find the noise floor again, keep the gain
    if (micAgcReady) {
        dsp_agcRestart(&micAgc);
    } else {
        dsp_agcInit(&micAgc, MIC_AGC_TARGET_DB, CONFIG_MIC_GAIN / 32768.0f,
                    CONFIG_MIC_AGC_START_DB);
        micAgcReady = true;
    }
#endif

#if CONFIG_MIC_OVERSAMPLE > 1
    return dsp_lowPassInit(&state->lowPass, CONFIG_MIC_OVERSAMPLE);
#else
    return 0;
#endif
}

void micFrame_terminate(struct micFrameState *state)
{
    dsp_lowPassTerminate(&state->lowPass);
}

size_t micFrame_condition(struct micFrameState *state, int16_t *buf, size_t len)
{
    size_t out = 0;

    for (size_t i = 0; i < len; i++) {
        int16_t sample = buf[i];

#if CONFIG_MIC_OVERSAMPLE > 1
        if (dsp_lowPassDecimate(&state->lowPass, &sample) == false)
            continue;
#endif

        sample = dsp_dcBlockFilter(&state->dcBlock, sample);
#ifdef CONFIG_MIC_AGC
        // The AGC applies the mic gain, without saturating
        buf[out++] = sample;
#else
        buf[out++] = s16_mulSat(sample, CONFIG_MIC_GAIN);
#endif
    }

#ifdef CONFIG_MIC_AGC
    dsp_agcProcess(&micAgc, buf, out);
#endif

    return out;
}

uint16_t micFrame_rms(const int16_t *frame, size_t len)
{
    if (len == 0)
        return 0;

    uint64_t acc = 0;
    for (size_t i = 0; i < len; i++)
        acc += (int32_t)frame[i] * (int32_t)frame[i];

    return (uint16_t)sqrtf((float)(acc / len));
}

bool micFrame_hasVoice(struct micFrameState *state, const int16_t *frame,
                       size_t len)
{
    if (state->openLevel == 0)
        return true;

    uint16_t rms = micFrame_rms(frame, len);

    if (rms >= state->openLevel) {
        state->open = true;
        state->hold = MIC_GATE_HOLD_FRAMES;
    } else if (state->open && (rms < state->closeLevel)) {
        if (state->hold > 0)
            state->hold -= 1;
        else
            state->open = false;
    }

    return state->open;
}
