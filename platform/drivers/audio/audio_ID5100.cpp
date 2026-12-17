/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Audio paths of the ID-5100 main unit, FM only: the receive path is the
 * analog chain of the receiver the rtx drives (the selected tuner's), gated
 * by the SUB's AF mute for its band. The microphone path needs no switching
 * in FM.
 *
 * No endpoint has a sampled stream yet: the main reaches the speaker and the
 * mic as samples only through the DSP's 8 kHz PCM link, which is not
 * implemented (dsp_host.c), so every device has no driver and a stream on
 * one fails with -ENODEV.
 */
#include <cstddef>
#include "interfaces/audio.h"
#include "Id5100Radio.hpp"

using namespace id5100;

const struct audioDevice outputDevices[] = {
    { NULL, 0, 0, SINK_MCU },
    { NULL, 0, 0, SINK_RTX },
    { NULL, 0, 0, SINK_SPK },
};

const struct audioDevice inputDevices[] = {
    { NULL, 0, 0, SOURCE_MIC },
    { NULL, 0, 0, SOURCE_RTX },
    { NULL, 0, 0, SOURCE_MCU },
};

/** The receiver the rtx drives: the selected tuner's. */
static Receiver &rtxReceiver()
{
    Radio &radio = Radio::instance();
    return radio.receiver(radio.activeBand());
}

void audio_init()
{
}

void audio_terminate()
{
}

void audio_connect(const enum AudioSource source, const enum AudioSink sink)
{
    if (source == SOURCE_RTX && sink == SINK_SPK)
        rtxReceiver().setAudio(true);
}

void audio_disconnect(const enum AudioSource source, const enum AudioSink sink)
{
    if (source == SOURCE_RTX && sink == SINK_SPK)
        rtxReceiver().setAudio(false);
}

bool audio_checkPathCompatibility(const enum AudioSource p1Source,
                                  const enum AudioSink p1Sink,
                                  const enum AudioSource p2Source,
                                  const enum AudioSink p2Sink)
{
    (void)p1Source;
    (void)p2Source;
    return p1Sink != p2Sink;
}
