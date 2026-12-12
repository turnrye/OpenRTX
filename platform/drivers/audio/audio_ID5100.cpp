/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Audio paths of the ID-5100 main unit, FM only: the receive path is
 * receiver A's analog chain, gated by the SUB's L_AFMUTE. The microphone
 * path needs no switching in FM.
 */
#include "interfaces/audio.h"
#include "Id5100Radio.hpp"

using namespace id5100;

void audio_init()
{
}

void audio_terminate()
{
}

void audio_connect(const enum AudioSource source, const enum AudioSink sink)
{
    if(source == SOURCE_RTX && sink == SINK_SPK)
        Radio::instance().receiver(Band::A).setAudio(true);
}

void audio_disconnect(const enum AudioSource source, const enum AudioSink sink)
{
    if(source == SOURCE_RTX && sink == SINK_SPK)
        Radio::instance().receiver(Band::A).setAudio(false);
}

bool audio_checkPathCompatibility(const enum AudioSource p1Source,
                                  const enum AudioSink p1Sink,
                                  const enum AudioSource p2Source,
                                  const enum AudioSink p2Sink)
{
    (void) p1Source;
    (void) p2Source;
    return p1Sink != p2Sink;
}
