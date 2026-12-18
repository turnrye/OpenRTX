/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include "core/dmr_audio.h"
#include "core/mic_frame.h"
#include "protocols/DMR/VoiceFrame.h"
#include "core/audio_stream.h"
#include "core/audio_path.h"
#include "core/threads.h"
#include "core/dsp.h"
#include "core/dmr_debug.h"
#include "core/vocoder.h"
#include "interfaces/delays.h"
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#if defined(CONFIG_DMR)

#define FRAME_SAMPLES 160                   /* 20 ms at 8 kHz, one AMBE frame */
#define DMA_BUF_SAMPLES (FRAME_SAMPLES * 2) /* Double-buffered DMA            */
#define QUEUE_FRAMES 8                      /* Playback queue depth           */

#ifndef CONFIG_MIC_OVERSAMPLE
#define CONFIG_MIC_OVERSAMPLE 1
#endif

#ifdef CONFIG_MIC_AGC
/*
 * Speech level at the AMBE encoder, in dB from the level the mic AGC holds it
 * at for every codec. At the AGC's level a CS7000-PLUS measured 11 dB louder
 * than the other stations on a DMR net, decoded at the same gain (-24.6 dBFS
 * RMS against a median of -35.5), with its peaks clipping.
 */
#ifndef CONFIG_DMR_ENCODE_LEVEL_DB
#define CONFIG_DMR_ENCODE_LEVEL_DB -10.0f
#endif

/*
 * Knee and ceiling of DMR's limiter, in dBFS at the AGC's level, before the
 * encode level: lower than the AGC's own -6 and -1 dBFS, so the peaks stay
 * well clear of full scale once the vocoder has resynthesised them.
 */
#define DMR_LIMIT_KNEE_DB -12.0f
#define DMR_LIMIT_CEILING_DB -3.0f
#endif

/*
 * Playback state. running is cleared by the playback thread when it ends on
 * its own, and the thread is only joined, and its path only released, by
 * whoever stops or restarts playback next. rxThreadLive tells them a thread is
 * still to be joined.
 */
static pathId rxPath;
static bool running = false;
static bool reqStop = false;
static bool rxThreadLive = false;

/* Ring buffer of AMBE frames waiting to be decoded and played. */
static uint8_t queue[QUEUE_FRAMES][DMR_CODEC_FRAME_BYTES];
static uint8_t readPos;
static uint8_t writePos;
static uint8_t numFrames;
static uint32_t droppedFrames; // Pushed while the queue was full
#if defined(CONFIG_CAT_DEBUG) || defined(CONFIG_DMR_AUDIO_STATS)
static struct dmrAudioStats stats;
#endif

static pthread_t thread;
#ifdef CONFIG_VOCODER_AMBE2
static long long startTick; // When playback was asked for: its route's delay
#endif
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;

#ifdef CONFIG_VOCODER_AMBE2
/*
 * A codec that plays and records by itself (vocoder_ops.routeStart(), the
 * ID-5100's DSP): the frames go to it and come from it, and the speech never
 * crosses to this CPU. As core/vocoder.c's route: polled a few times a
 * frame, the frames sent at most ROUTE_LEAD_FRAMES ahead of the speech.
 */
#define ROUTE_POLL_MS 5u
#define ROUTE_FRAME_MS 20
#define ROUTE_LEAD_FRAMES 3

/**
 * The provider's route hooks, NULL without them.
 */
static const struct vocoder_ops *routed(void)
{
    const struct vocoder_ops *ops = vocoder_provider(VOCODER_AMBE2);

    if ((ops == NULL) || (ops->routeStart == NULL))
        return NULL;
    return ops;
}

/**
 * Play through the route until stopped.
 * @return false if the route could not start: play on samples instead.
 */
static bool playRouted(pathId path)
{
    const struct vocoder_ops *ops = routed();

    if ((ops == NULL) || (ops->routeStart(path, false) != 0))
        return false;
#if defined(CONFIG_CAT_DEBUG) || defined(CONFIG_DMR_AUDIO_STATS)
    stats.routes += 1;
    stats.routeReadyMs = (uint32_t)(getTick() - startTick);
    stats.queuedAtRoute = numFrames;
#endif

    long long playedTo = 0;
    uint32_t played = 0;

    while (reqStop == false) {
        if (audioPath_getStatus(path) != PATH_OPEN)
            break;

        const long long now = getTick();
        if (playedTo < now)
            playedTo = now;

        uint8_t frame[DMR_CODEC_FRAME_BYTES];
        bool haveFrame = false;
        if ((playedTo - now) < (ROUTE_LEAD_FRAMES * ROUTE_FRAME_MS)) {
            pthread_mutex_lock(&mutex);
            if (numFrames > 0) {
                memcpy(frame, queue[readPos], DMR_CODEC_FRAME_BYTES);
                readPos = (readPos + 1) % QUEUE_FRAMES;
                numFrames -= 1;
                haveFrame = true;
            }
            pthread_mutex_unlock(&mutex);
        }

        if (haveFrame) {
            ops->routePlay(frame, 100);
            playedTo += ROUTE_FRAME_MS;
            played += 1;
#if defined(CONFIG_CAT_DEBUG) || defined(CONFIG_DMR_AUDIO_STATS)
            stats.decoded += 1;
#endif
        } else {
            sleepFor(0u, ROUTE_POLL_MS);
        }
    }

    ops->routeStop();
    dmrDebug_log(DMR_DBG_INFO, "audio: routed playback ended, %lu frames",
                 (unsigned long)played);
    return true;
}
#endif

/**
 * Playback thread: pull one AMBE frame per DMA slot, decode it into the idle
 * output buffer, and hand it to the stream. When the queue is empty the slot is
 * filled with silence so the DAC keeps running without underrunning.
 */
static void *playbackFunc(void *arg)
{
    pathId path = *((pathId *)arg);
    int16_t audioBuf[DMA_BUF_SAMPLES];

    /*
     * Bring the vocoder up here, on this thread's generous stack: the codec uses
     * far more of it than the rtx thread that starts playback has to spare.
     */
    if (dmr_codec_init() == false) {
        dmrDebug_log(DMR_DBG_INFO, "audio: playback not started, no vocoder");
        running = false;
        return NULL;
    }

#ifdef CONFIG_VOCODER_AMBE2
    if (playRouted(path)) {
        running = false;
        return NULL;
    }
#endif

    memset(audioBuf, 0, sizeof(audioBuf));
    streamId os = audioStream_start(path, audioBuf, DMA_BUF_SAMPLES, 8000,
                                    STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (os < 0) {
        dmrDebug_log(DMR_DBG_INFO,
                     "audio: playback not started, output "
                     "stream error %d",
                     (int)os);
        running = false;
        return NULL;
    }

    outputStream_sync(os, false);

    /*
     * Frames played, and slots that went out silent between two frames: a
     * burst missed, or playback running ahead of the frames coming in.
     */
    uint32_t played = 0;
    uint32_t gaps = 0;
    uint32_t silentRun = 0;

    while (reqStop == false) {
        if (audioPath_getStatus(path) != PATH_OPEN) {
            dmrDebug_log(DMR_DBG_INFO, "audio: playback stopped, speaker path "
                                       "taken over");
            break;
        }

        uint8_t frame[DMR_CODEC_FRAME_BYTES];
        bool haveFrame = false;

        pthread_mutex_lock(&mutex);
        if (numFrames > 0) {
            memcpy(frame, queue[readPos], DMR_CODEC_FRAME_BYTES);
            readPos = (readPos + 1) % QUEUE_FRAMES;
            numFrames -= 1;
            haveFrame = true;
        }
        pthread_mutex_unlock(&mutex);

        stream_sample_t *buf = outputStream_getIdleBuffer(os);
        if (buf == NULL) {
            dmrDebug_log(DMR_DBG_INFO, "audio: playback stopped, output "
                                       "stream lost");
            break;
        }

        if (haveFrame) {
            dmr_codec_decode(buf, frame);
            if (played > 0)
                gaps += silentRun;
#if defined(CONFIG_CAT_DEBUG) || defined(CONFIG_DMR_AUDIO_STATS)
            stats.decoded += 1;
            if (played > 0)
                stats.gaps += silentRun;
#endif
            silentRun = 0;
            played += 1;
        } else {
            memset(buf, 0, FRAME_SAMPLES * sizeof(stream_sample_t));
            silentRun += 1;
        }

        outputStream_sync(os, true);
    }

    audioStream_stop(os);
    dmrDebug_log(DMR_DBG_INFO,
                 "audio: playback ended, %lu frames, %lu gaps, %lu dropped",
                 (unsigned long)played, (unsigned long)gaps,
                 (unsigned long)droppedFrames);
    running = false;
    return NULL;
}

/**
 * Stop the playback thread, if there is one, and release its path, whether the
 * thread is still playing or has already ended on its own.
 */
static void reapPlayback()
{
    if (rxThreadLive) {
        reqStop = true;
        pthread_join(thread, NULL);
        audioPath_release(rxPath);
        rxThreadLive = false;
    }

    running = false;
}

bool dmrAudio_startRx(void)
{
    if (running)
        return true;

    reapPlayback();

    /* Cheap check here; the actual init runs on the playback thread's stack. */
    if (dmr_codec_available() == false)
        return false;

    rxPath = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    if (audioPath_getStatus(rxPath) != PATH_OPEN) {
        audioPath_release(rxPath);
        return false;
    }

    readPos = 0;
    writePos = 0;
    numFrames = 0;
    droppedFrames = 0;
#ifdef CONFIG_VOCODER_AMBE2
    startTick = getTick();
#endif
    reqStop = false;
    running = true;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
#if defined(_MIOSIX)
    pthread_attr_setstacksize(&attr, CODEC2_THREAD_STKSIZE);
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&attr, &param);
#endif

    if (pthread_create(&thread, &attr, playbackFunc, &rxPath) != 0) {
        running = false;
        audioPath_release(rxPath);
        return false;
    }

    rxThreadLive = true;
    return true;
}

void dmrAudio_stopRx(void)
{
    reapPlayback();
}

bool dmrAudio_running(void)
{
    return running;
}

void dmrAudio_pushFrame(const uint8_t frame[DMR_CODEC_FRAME_BYTES])
{
#if defined(CONFIG_CAT_DEBUG) || defined(CONFIG_DMR_AUDIO_STATS)
    stats.received += 1;
#endif

    if (running == false) {
#if defined(CONFIG_CAT_DEBUG) || defined(CONFIG_DMR_AUDIO_STATS)
        stats.refused += 1;
#endif
        return;
    }

    pthread_mutex_lock(&mutex);
    if (numFrames < QUEUE_FRAMES) {
        memcpy(queue[writePos], frame, DMR_CODEC_FRAME_BYTES);
        writePos = (writePos + 1) % QUEUE_FRAMES;
        numFrames += 1;
    } else {
        droppedFrames += 1;
#if defined(CONFIG_CAT_DEBUG) || defined(CONFIG_DMR_AUDIO_STATS)
        stats.dropped += 1;
#endif
    }
    pthread_mutex_unlock(&mutex);
}

#if defined(CONFIG_CAT_DEBUG) || defined(CONFIG_DMR_AUDIO_STATS)
void dmrAudio_getStats(struct dmrAudioStats *out)
{
    *out = stats;
}
#endif

/*
 * Transmit side: capture the microphone, encode it and hand the AMBE frames to
 * the baseband, which takes them on its own thread as each voice burst goes
 * out. The queue is a single-producer/single-consumer ring with no lock, so
 * that taking a frame never holds the baseband up: head is written only by the
 * encode thread, tail only by the baseband; both are word-aligned reads and
 * writes. The baseband takes frames only while capture runs, so starting and
 * stopping it can reset the queue.
 */
#define TX_QUEUE_FRAMES 8

static uint8_t txQueue[TX_QUEUE_FRAMES][DMR_CODEC_FRAME_BYTES];
static volatile uint32_t txHead;
static volatile uint32_t txTail;
static pathId txPath;
static bool txRunning = false;    // Cleared by the thread if it ends on its own
static bool txReqStop = false;
static bool txThreadLive = false; // A capture thread is still to be joined
static pthread_t txThread;

/**
 * Capture/encode thread: pull one 20 ms chunk of microphone audio at a time,
 * decimate it to 8 kHz mono, encode it to a 9-byte AMBE frame and queue it.
 */
static void *captureFunc(void *arg)
{
    pathId path = *((pathId *)arg);
    struct micFrameState mic;
#ifdef CONFIG_MIC_AGC
    struct limiter level;
    dsp_limiterInit(&level, CONFIG_DMR_ENCODE_LEVEL_DB,
                    DMR_LIMIT_KNEE_DB + CONFIG_DMR_ENCODE_LEVEL_DB,
                    DMR_LIMIT_CEILING_DB + CONFIG_DMR_ENCODE_LEVEL_DB);
#endif

    stream_sample_t *adcBuf = NULL;

    /* Set up first: the exit path releases it. */
    if (micFrame_init(&mic) < 0)
        goto freebuf;

    /* Oversampled ADC buffer is too big for the stack. */
    adcBuf = malloc(DMA_BUF_SAMPLES * CONFIG_MIC_OVERSAMPLE
                    * sizeof(stream_sample_t));
    if (adcBuf == NULL)
        goto freebuf;

    if (dmr_codec_init() == false)
        goto freebuf;

#ifdef CONFIG_VOCODER_AMBE2
    {
        /* The codec records by itself: take its frames as they come */
        const struct vocoder_ops *ops = routed();
        if ((ops != NULL) && (ops->routeStart(path, true) == 0)) {
            while (txReqStop == false) {
                if (audioPath_getStatus(path) != PATH_OPEN)
                    break;
                uint8_t frame[DMR_CODEC_FRAME_BYTES];
                if (ops->routeRecord(frame) != 0) {
                    sleepFor(0u, ROUTE_POLL_MS);
                    continue;
                }
                if ((txHead - txTail) < TX_QUEUE_FRAMES) {
                    memcpy(txQueue[txHead % TX_QUEUE_FRAMES], frame,
                           DMR_CODEC_FRAME_BYTES);
                    __sync_synchronize();
                    txHead += 1;
                }
            }
            ops->routeStop();
            goto freebuf;
        }
    }
#endif

    streamId is = audioStream_start(path, adcBuf,
                                    DMA_BUF_SAMPLES * CONFIG_MIC_OVERSAMPLE,
                                    8000 * CONFIG_MIC_OVERSAMPLE,
                                    STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (is < 0)
        goto freebuf;

    while (txReqStop == false) {
        if (audioPath_getStatus(path) != PATH_OPEN)
            break;

        dataBlock_t audio = inputStream_getData(is);
        if ((audio.data == NULL) || (audio.len == 0))
            break;

        /* One buffer is FRAME_SAMPLES*oversample raw samples; decimate to 160. */
        size_t n = micFrame_condition(&mic, audio.data, audio.len);

        /* Without voice the silence frame goes out, as other radios send. */
        uint8_t frame[DMR_CODEC_FRAME_BYTES];
        if (micFrame_hasVoice(&mic, audio.data, n)) {
#ifdef CONFIG_MIC_AGC
            dsp_limiterProcess(&level, audio.data, n);
#endif
            dmr_codec_encode(frame, audio.data);
        } else
            memcpy(frame, DMR_VOICE_SILENCE_FRAME, DMR_CODEC_FRAME_BYTES);

        if ((txHead - txTail) < TX_QUEUE_FRAMES) {
            memcpy(txQueue[txHead % TX_QUEUE_FRAMES], frame,
                   DMR_CODEC_FRAME_BYTES);
            __sync_synchronize();
            txHead += 1;
        }
    }

    audioStream_terminate(is);

freebuf:
    free(adcBuf);
    micFrame_terminate(&mic);
    txRunning = false;
    return NULL;
}

/**
 * Stop the capture thread, if there is one, and release its path, whether the
 * thread is still capturing or has already ended on its own. Frames encoded
 * for a transmission that is over are not handed out.
 */
static void reapCapture()
{
    if (txThreadLive) {
        txReqStop = true;
        pthread_join(txThread, NULL);
        audioPath_release(txPath);
        txThreadLive = false;
    }

    txTail = txHead;
    txRunning = false;
}

bool dmrAudio_startTx(void)
{
    if (txRunning)
        return true;

    reapCapture();

    if (dmr_codec_available() == false)
        return false;

    txPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
    if (audioPath_getStatus(txPath) != PATH_OPEN) {
        audioPath_release(txPath);
        return false;
    }

    txHead = 0;
    txTail = 0;
    txReqStop = false;
    txRunning = true;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
#if defined(_MIOSIX)
    pthread_attr_setstacksize(&attr, CODEC2_THREAD_STKSIZE);
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&attr, &param);
#endif

    if (pthread_create(&txThread, &attr, captureFunc, &txPath) != 0) {
        txRunning = false;
        audioPath_release(txPath);
        return false;
    }

    txThreadLive = true;
    return true;
}

void dmrAudio_stopTx(void)
{
    reapCapture();
}

bool dmrAudio_txRunning(void)
{
    return txRunning;
}

bool dmrAudio_popFrame(uint8_t frame[DMR_CODEC_FRAME_BYTES])
{
    if (txHead == txTail)
        return false;

    memcpy(frame, txQueue[txTail % TX_QUEUE_FRAMES], DMR_CODEC_FRAME_BYTES);
    __sync_synchronize();
    txTail += 1;
    return true;
}

#endif /* CONFIG_DMR */
