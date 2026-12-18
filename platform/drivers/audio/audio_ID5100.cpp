/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Audio paths of the ID-5100 main unit. The receive path is the analog
 * chain of the receiver the rtx drives (the selected tuner's), gated by the
 * SUB's AF mute for its band; the microphone path needs no switching in FM.
 *
 * Sampled audio goes through the DSP, over its 8 kHz PCM link (dsp_host.c):
 * the speaker device streams into its 0x17 player, mixed with the beeps, on
 * the speaker of the rtx's receiver (DASEL, as stock's player does), and
 * the mic device reads the SC-1445 TX ADC, which the id5100-dsp firmware
 * sends as 0x18 frames. Both take 8 kHz streams; the speaker double
 * buffered, the shape the codec uses (core/audio_codec.c).
 */
#include <cerrno>
#include <cstddef>
#include "interfaces/audio.h"
#include "Id5100Radio.hpp"
#include "dsp_host.h"
#include "audio_ID5100.h"

using namespace id5100;

namespace
{

constexpr uint32_t PCM_RATE = 8000;
constexpr unsigned MIC_WAIT_MS = 200; // the DSP sends a frame every 10 ms

/* One stream per device at a time: the audio stream layer's rule */
uint8_t spkIdle;           // the half the writer fills next
volatile bool spkStopping; // stop(): end at the next sync
uint8_t micFill;           // the half the next sync reads into
uint8_t micReady;          // the half data() hands out
struct audioId5100Diag diag;

int spkStart(const uint8_t instance, const void *config, struct streamCtx *ctx)
{
    (void)instance;
    (void)config;
    if ((ctx->sampleRate != PCM_RATE) || (ctx->bufMode != BUF_CIRC_DOUBLE)
        || (ctx->bufSize < 2)) {
        diag.spkRejects++;
        return -EINVAL;
    }

    diag.spkStarts++;
    spkIdle = 0;
    spkStopping = false;
    ctx->running = 1;
    dspHost_voiceOpen();
    return 0;
}

int spkData(struct streamCtx *ctx, stream_sample_t **buf)
{
    const size_t half = ctx->bufSize / 2;
    *buf = ctx->buffer + spkIdle * half;
    return static_cast<int>(half);
}

int spkSync(struct streamCtx *ctx, uint8_t dirty)
{
    if (ctx->running == 0)
        return -1;

    // The half just written goes to the player's FIFO, which blocks while it
    // is full: the writer runs at the stream's pace
    if (dirty) {
        const size_t half = ctx->bufSize / 2;
        dspHost_voiceWrite(ctx->buffer + spkIdle * half, half);
        spkIdle ^= 1;
        diag.spkSyncs++;
    }

    if (spkStopping) {
        dspHost_voiceClose();
        ctx->running = 0;
    }

    return 0;
}

void spkStop(struct streamCtx *ctx)
{
    (void)ctx;
    spkStopping = true;
}

void spkTerminate(struct streamCtx *ctx)
{
    dspHost_voiceClose();
    ctx->running = 0;
}

int micStart(const uint8_t instance, const void *config, struct streamCtx *ctx)
{
    (void)instance;
    (void)config;
    if ((ctx->sampleRate != PCM_RATE) || (ctx->bufSize < 2)) {
        diag.micFails++;
        return -EINVAL;
    }

    const int ret = dspHost_micStart();
    if (ret < 0) {
        diag.micFails++;
        return ret;
    }

    diag.micStarts++;
    micFill = 0;
    micReady = 0;
    ctx->running = 1;
    return 0;
}

int micData(struct streamCtx *ctx, stream_sample_t **buf)
{
    if (ctx->bufMode == BUF_LINEAR) {
        *buf = ctx->buffer;
        return static_cast<int>(ctx->bufSize);
    }

    const size_t half = ctx->bufSize / 2;
    *buf = ctx->buffer + micReady * half;
    return static_cast<int>(half);
}

int micSync(struct streamCtx *ctx, uint8_t dirty)
{
    (void)dirty;
    if (ctx->running == 0)
        return -1;

    // Linear: the whole buffer, then the stream ends; double: one half
    const bool linear = (ctx->bufMode == BUF_LINEAR);
    const size_t n = linear ? ctx->bufSize : (ctx->bufSize / 2);
    stream_sample_t *dst = ctx->buffer + (linear ? 0 : micFill * n);
    if (dspHost_micRead(dst, n, MIC_WAIT_MS) < 0) {
        diag.micFails++;
        dspHost_micStop();
        ctx->running = 0;
        return -1;
    }

    if (linear) {
        dspHost_micStop();
        ctx->running = 0;
    } else {
        micReady = micFill;
        micFill ^= 1;
    }

    return 0;
}

void micStop(struct streamCtx *ctx)
{
    dspHost_micStop();
    ctx->running = 0;
}

const struct audioDriver spkDriver = {
    spkStart, spkData, spkSync, spkStop, spkTerminate,
};

const struct audioDriver micDriver = {
    micStart, micData, micSync, micStop, micStop,
};

} // namespace

void audioId5100_diag(struct audioId5100Diag *out)
{
    *out = diag;
}

const struct audioDevice outputDevices[] = {
    { NULL, 0, 0, SINK_MCU },
    { NULL, 0, 0, SINK_RTX },
    { &spkDriver, 0, 0, SINK_SPK },
};

const struct audioDevice inputDevices[] = {
    { &micDriver, 0, 0, SOURCE_MIC },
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
