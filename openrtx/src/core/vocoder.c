/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/vocoder.h"
#include "core/audio_stream.h"
#include "core/threads.h"
#include "core/mic_frame.h"
#include "interfaces/delays.h"
#include "hwconfig.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#ifndef CONFIG_MIC_OVERSAMPLE
#define CONFIG_MIC_OVERSAMPLE 1
#endif

/* Sample rate of the speech, and samples of the double-buffered DMA */
#define SAMPLE_RATE 8000
#define DMA_BUF_SAMPLES (VOCODER_FRAME_SAMPLES * 2)

/* A frame in the queue */
struct queuedFrame {
    uint8_t bytes[VOCODER_MAX_FRAME_BYTES];
    uint8_t gainPercent; ///< Output scaling of the decoded frame
};

static const struct vocoder_ops *codec;
static pathId audioPath;
static bool isRunning = false;
static bool reqStop = false;
static pthread_t codecThread;
static pthread_attr_t codecAttr;
static pthread_mutex_t data_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t init_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wakeup_cond = PTHREAD_COND_INITIALIZER;

static size_t readPos;
static size_t writePos;
static size_t numElements;
static struct vocoderStats stats;
static struct queuedFrame queue[VOCODER_QUEUE_DEPTH];

/**
 * Take the oldest frame of the queue.
 *
 * @return true if there was one.
 */
static bool takeFrame(struct queuedFrame *frame)
{
    bool got = false;

    pthread_mutex_lock(&data_mutex);
    if (numElements != 0) {
        *frame = queue[readPos];
        readPos = (readPos + 1) % VOCODER_QUEUE_DEPTH;
        if (numElements >= VOCODER_QUEUE_DEPTH)
            pthread_cond_signal(&wakeup_cond);

        numElements -= 1;
        got = true;
    }
    pthread_mutex_unlock(&data_mutex);

    return got;
}

/**
 * Queue an encoded frame; if the queue is full, the oldest is dropped.
 */
static void putFrame(const struct queuedFrame *frame)
{
    pthread_mutex_lock(&data_mutex);
    if (numElements >= VOCODER_QUEUE_DEPTH) {
        readPos = (readPos + 1) % VOCODER_QUEUE_DEPTH;
        stats.overruns += 1;
    }

    queue[writePos] = *frame;
    writePos = (writePos + 1) % VOCODER_QUEUE_DEPTH;

    if (numElements == 0)
        pthread_cond_signal(&wakeup_cond);

    if (numElements < VOCODER_QUEUE_DEPTH)
        numElements += 1;

    pthread_mutex_unlock(&data_mutex);
}

static void *encodeFunc(void *arg)
{
    pathId iPath = *((pathId *)arg);
    struct micFrameState mic;
    stream_sample_t *adcBuf = NULL;
    streamId iStream;

    // Set up first: the exit path releases it
    if (micFrame_init(&mic) < 0)
        goto exit;

    // Allocate on the heap, as the stack isn't big enough for oversampling
    // above 2 or so.
    adcBuf = malloc(DMA_BUF_SAMPLES * CONFIG_MIC_OVERSAMPLE
                    * sizeof(stream_sample_t));
    if (adcBuf == NULL)
        goto exit;

    iStream = audioStream_start(iPath, adcBuf,
                                DMA_BUF_SAMPLES * CONFIG_MIC_OVERSAMPLE,
                                SAMPLE_RATE * CONFIG_MIC_OVERSAMPLE,
                                STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (iStream < 0)
        goto exit;

    while (reqStop == false) {
        // Invalid audio path, quit
        if (audioPath_getStatus(iPath) != PATH_OPEN)
            break;

        dataBlock_t audio = inputStream_getData(iStream);
        if ((audio.data == NULL) || (audio.len == 0))
            break;

        // Each inputStream_getData call returns one half of the double
        // buffer: VOCODER_FRAME_SAMPLES * CONFIG_MIC_OVERSAMPLE raw samples,
        // conditioned into one frame as for the other codecs.
        micFrame_condition(&mic, audio.data, audio.len);

        struct queuedFrame frame;
        codec->encode(audio.data, frame.bytes);
        frame.gainPercent = 100;
        stats.encoded += 1;
        putFrame(&frame);
    }

    audioStream_terminate(iStream);

exit:
    free(adcBuf);
    micFrame_terminate(&mic);

    // In case thread terminates due to invalid path or stream error, detach
    // it to ensure that its memory gets freed by the OS.
    if (reqStop == false)
        pthread_detach(pthread_self());

    isRunning = false;
    return NULL;
}

/**
 * Scale a decoded frame by a gain in percent.
 *
 * @param pcm: the frame, VOCODER_FRAME_SAMPLES.
 * @param gainPercent: gain.
 */
static void applyGain(int16_t *pcm, const uint8_t gainPercent)
{
    for (size_t i = 0; i < VOCODER_FRAME_SAMPLES; i++)
        pcm[i] = (int16_t)((pcm[i] * gainPercent) / 100);
}

static void *decodeFunc(void *arg)
{
    pathId oPath = *((pathId *)arg);
    int16_t audioBuf[DMA_BUF_SAMPLES];

    // Open output stream
    memset(audioBuf, 0x00, DMA_BUF_SAMPLES * sizeof(stream_sample_t));
    streamId oStream = audioStream_start(oPath, audioBuf, DMA_BUF_SAMPLES,
                                         SAMPLE_RATE,
                                         STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (oStream < 0) {
        pthread_detach(pthread_self());
        isRunning = false;
        return NULL;
    }

    stats.starts += 1;

    // Synchronise with the output stream before writing the first buffer,
    // to avoid writing the half being played (cracking noises otherwise).
    outputStream_sync(oStream, false);

    while (reqStop == false) {
        // Invalid path, quit
        if (audioPath_getStatus(oPath) != PATH_OPEN) {
            stats.exitPath += 1;
            break;
        }

        struct queuedFrame frame;
        const bool newData = takeFrame(&frame);

        stream_sample_t *outBuf = outputStream_getIdleBuffer(oStream);
        if (outBuf == NULL) {
            stats.exitBuffer += 1;
            break;
        }

        if (newData) {
            stats.played += 1;
            if (codec->decode(frame.bytes, outBuf) < 0)
                memset(outBuf, 0x00, VOCODER_FRAME_SAMPLES * sizeof(int16_t));
            else if (frame.gainPercent != 100)
                applyGain(outBuf, frame.gainPercent);
        } else {
            stats.silence += 1;
            memset(outBuf, 0x00, VOCODER_FRAME_SAMPLES * sizeof(int16_t));
        }

        if (outputStream_sync(oStream, true) == false)
            stats.syncFail += 1;
    }

    // Stop stream and wait until its effective termination
    audioStream_stop(oStream);

    if (reqStop == false)
        pthread_detach(pthread_self());

    isRunning = false;
    return NULL;
}

/*
 * A codec that plays and records by itself (vocoder_ops.routeStart()):
 * frames pass between the queue and the codec, polled at a few times the
 * frame rate, while the path stays open.
 */
#define ROUTE_POLL_MS 5u

/*
 * Frames played ahead of real time, at most: the codec's own queue holds a
 * few (the ID-5100's DSP four), so a burst of frames from the mode goes
 * out at the speech's pace, never faster than the codec plays it.
 */
#define FRAME_MS ((VOCODER_FRAME_SAMPLES * 1000) / SAMPLE_RATE)
#define ROUTE_LEAD_FRAMES 3

static void *routeFunc(void *arg, const bool encode)
{
    pathId path = *((pathId *)arg);

    const int ret = codec->routeStart(path, encode);
    if (ret == -ENOTSUP)
        return encode ? encodeFunc(arg) : decodeFunc(arg);

    if (ret < 0) {
        pthread_detach(pthread_self());
        isRunning = false;
        return NULL;
    }

    if (encode == false)
        stats.starts += 1;

    long long playedTo = 0; // when the frames sent will have played

    while (reqStop == false) {
        if (audioPath_getStatus(path) != PATH_OPEN) {
            if (encode == false)
                stats.exitPath += 1;
            break;
        }

        struct queuedFrame frame;
        bool busy = false;
        if (encode) {
            if (codec->routeRecord(frame.bytes) == 0) {
                frame.gainPercent = 100;
                stats.encoded += 1;
                putFrame(&frame);
                busy = true;
            }
        } else {
            const long long now = getTick();
            if (playedTo < now)
                playedTo = now;
            const bool room = (playedTo - now) < (ROUTE_LEAD_FRAMES * FRAME_MS);
            if (room && takeFrame(&frame)) {
                stats.played += 1;
                codec->routePlay(frame.bytes, frame.gainPercent);
                playedTo += FRAME_MS;
                busy = true;
            }
        }

        if (busy == false)
            sleepFor(0u, ROUTE_POLL_MS);
    }

    codec->routeStop();

    if (reqStop == false)
        pthread_detach(pthread_self());

    isRunning = false;
    return NULL;
}

static void *routeEncodeFunc(void *arg)
{
    return routeFunc(arg, true);
}

static void *routeDecodeFunc(void *arg)
{
    return routeFunc(arg, false);
}

static void stopThread(void)
{
    reqStop = true;
    pthread_join(codecThread, NULL);
    isRunning = false;

#ifdef __ZEPHYR__
    void *addr;
    size_t size;

    pthread_attr_getstack(&codecAttr, &addr, &size);
    free(addr);
#endif
}

static int startThread(const pathId path, void *(*func)(void *))
{
    // Bad incoming path
    if (audioPath_getStatus(path) != PATH_OPEN)
        return -EINVAL;

    // Only one call at a time can start the thread.
    pthread_mutex_lock(&init_mutex);
    if (isRunning) {
        // Same path as before, path open, codec already running: all good.
        if (path == audioPath) {
            pthread_mutex_unlock(&init_mutex);
            return 0;
        }

        // New path takes over the current one only if it has an higher
        // priority or the current one is closed/suspended.
        pathInfo_t newPath = audioPath_getInfo(path);
        pathInfo_t curPath = audioPath_getInfo(audioPath);
        if ((curPath.status == PATH_OPEN) && (curPath.prio >= newPath.prio)) {
            pthread_mutex_unlock(&init_mutex);
            return -EBUSY;
        } else {
            stopThread();
        }
    }

    // A new stream to decode, the thread stopped
    if (((func == decodeFunc) || (func == routeDecodeFunc))
        && (codec->reset != NULL))
        codec->reset();

    isRunning = true;
    audioPath = path;
    pthread_mutex_unlock(&init_mutex);

    readPos = 0;
    writePos = 0;
    numElements = 0;
    reqStop = false;

    pthread_attr_init(&codecAttr);

#if defined(_MIOSIX)
    pthread_attr_setstacksize(&codecAttr, VOCODER_THREAD_STKSIZE);

    // Same priority as the RTX thread.
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&codecAttr, &param);
#elif defined(__ZEPHYR__)
    void *codec_thread_stack = malloc(VOCODER_THREAD_STKSIZE);
    pthread_attr_setstack(&codecAttr, codec_thread_stack,
                          VOCODER_THREAD_STKSIZE);
#endif

    int ret = pthread_create(&codecThread, &codecAttr, func, &audioPath);
    if (ret != 0)
        isRunning = false;

    return isRunning ? 0 : -EAGAIN;
}

/*
 * The providers the target names, if any (vocoder_provider()).
 */
#ifdef CONFIG_VOCODER_IMBE
extern const struct vocoder_ops CONFIG_VOCODER_IMBE;
#endif
#ifdef CONFIG_VOCODER_AMBE_DSTAR
extern const struct vocoder_ops CONFIG_VOCODER_AMBE_DSTAR;
#endif
#ifdef CONFIG_VOCODER_AMBE2
extern const struct vocoder_ops CONFIG_VOCODER_AMBE2;
#endif
#ifdef CONFIG_VOCODER_CODEC2
extern const struct vocoder_ops CONFIG_VOCODER_CODEC2;
#endif

const struct vocoder_ops *vocoder_provider(const enum vocoderCodec codec)
{
    switch (codec) {
#ifdef CONFIG_VOCODER_IMBE
        case VOCODER_IMBE:
            return &CONFIG_VOCODER_IMBE;
#endif
#ifdef CONFIG_VOCODER_AMBE_DSTAR
        case VOCODER_AMBE_DSTAR:
            return &CONFIG_VOCODER_AMBE_DSTAR;
#endif
#ifdef CONFIG_VOCODER_AMBE2
        case VOCODER_AMBE2:
            return &CONFIG_VOCODER_AMBE2;
#endif
#ifdef CONFIG_VOCODER_CODEC2
        case VOCODER_CODEC2:
            return &CONFIG_VOCODER_CODEC2;
#endif
        default:
            return NULL;
    }
}

int vocoder_init(const struct vocoder_ops *ops)
{
    isRunning = false;
    readPos = 0;
    writePos = 0;
    numElements = 0;
    codec = ops;

    if (codec == NULL)
        return -ENOTSUP;

    return codec->init();
}

void vocoder_terminate(void)
{
    if (isRunning)
        stopThread();

    if (codec != NULL)
        codec->terminate();
}

int vocoder_startEncode(const pathId path)
{
    if ((codec == NULL) || (codec->encode == NULL))
        return -ENOTSUP;

    return startThread(path, (codec->routeStart != NULL) ? routeEncodeFunc :
                                                           encodeFunc);
}

int vocoder_startDecode(const pathId path)
{
    if (codec == NULL)
        return -ENOTSUP;

    return startThread(path, (codec->routeStart != NULL) ? routeDecodeFunc :
                                                           decodeFunc);
}

void vocoder_stop(const pathId path)
{
    if (isRunning == false)
        return;

    if (audioPath != path)
        return;

    stopThread();
}

bool vocoder_running(void)
{
    return isRunning;
}

bool vocoder_queueEmpty(const pathId path)
{
    if ((isRunning == false) || (audioPath != path))
        return true;

    return numElements == 0;
}

int vocoder_popFrame(uint8_t *frame, const bool blocking)
{
    if (isRunning == false)
        return -EPERM;

    // No data available and non-blocking call: just return.
    if ((numElements == 0) && (blocking == false))
        return -EAGAIN;

    // Blocking call: wait until some data is pushed
    pthread_mutex_lock(&data_mutex);
    while ((numElements == 0) && isRunning)
        pthread_cond_wait(&wakeup_cond, &data_mutex);

    if (numElements == 0) {
        pthread_mutex_unlock(&data_mutex);
        return -EPERM;
    }

    struct queuedFrame element = queue[readPos];
    readPos = (readPos + 1) % VOCODER_QUEUE_DEPTH;
    numElements -= 1;
    pthread_mutex_unlock(&data_mutex);

    memcpy(frame, element.bytes, codec->frameBytes);
    return 0;
}

int vocoder_pushFrame(const uint8_t *frame, const bool blocking,
                      const uint8_t gainPercent)
{
    if (isRunning == false)
        return -EPERM;

    struct queuedFrame element;
    memcpy(element.bytes, frame, codec->frameBytes);
    element.gainPercent = gainPercent;

    // No space available and non-blocking call: return
    if ((numElements >= VOCODER_QUEUE_DEPTH) && (blocking == false)) {
        stats.pushFull += 1;
        return -EAGAIN;
    }

    // Blocking call: wait until there is some free space
    pthread_mutex_lock(&data_mutex);
    while (numElements >= VOCODER_QUEUE_DEPTH)
        pthread_cond_wait(&wakeup_cond, &data_mutex);

    queue[writePos] = element;
    writePos = (writePos + 1) % VOCODER_QUEUE_DEPTH;
    numElements += 1;
    stats.pushed += 1;

    pthread_mutex_unlock(&data_mutex);
    return 0;
}

void vocoder_getStats(struct vocoderStats *out)
{
    *out = stats;
}
