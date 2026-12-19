/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/audio_stream.h"
#include "core/audio_codec.h"
#include <pthread.h>
#include "core/threads.h"
// codec2 system library has a weird include prefix; the emscripten build uses
// the bundled subproject like the embedded targets do.
#if defined(PLATFORM_LINUX) && !defined(__EMSCRIPTEN__) && !defined(__ANDROID__)
#include <codec2/codec2.h>
#else
#include "codec2.h"
#endif
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include "core/dsp.h"
#include "core/utils.h"
#include "hwconfig.h"
#ifdef CONFIG_VOCODER_CODEC2
#include "core/vocoder.h"
#endif

#define BUF_SIZE 4
#define CODEC2_FRAME_SAMPLES 160 /* Samples per codec2 3200-mode frame */
#define DMA_BUF_SAMPLES (CODEC2_FRAME_SAMPLES * 2) /* Double-buffered DMA */

#ifndef CONFIG_MIC_GAIN
#define CONFIG_MIC_GAIN 1
#endif

#ifndef CONFIG_MIC_OVERSAMPLE
#define CONFIG_MIC_OVERSAMPLE 1
#endif

static pathId audioPath;
static uint8_t decodeGain;

static uint8_t initCnt = 0;
static bool running;

static bool reqStop;
static pthread_t codecThread;
static pthread_attr_t codecAttr;
static pthread_mutex_t data_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t init_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wakeup_cond = PTHREAD_COND_INITIALIZER;

static uint8_t readPos;
static uint8_t writePos;
static uint8_t numElements;
static uint64_t dataBuffer[BUF_SIZE];

static void *encodeFunc(void *arg);
static void *decodeFunc(void *arg);
static struct codecDiag diag;

/*
 * Codec 2 on a coprocessor (CONFIG_VOCODER_CODEC2): when preferred, a
 * session runs on the codec thread of core/vocoder.h with that provider,
 * set up at its start and released at its end, so no other mode's codec is
 * disturbed; the MCU's Codec 2 runs only if the provider fails to start.
 */
static bool provPreferred;
static bool provBlocked; /* a test's override: the MCU's Codec 2 only */
#ifdef CONFIG_VOCODER_CODEC2
static bool provRun;     /* the session in force is the provider's */
#endif

static bool startThread(const pathId path, void *(*func)(void *),
                        const uint8_t gain);
static void stopThread();
static void threadStopped();

void codec_init()
{
    pthread_mutex_lock(&init_mutex);
    initCnt += 1;
    pthread_mutex_unlock(&init_mutex);

    if (initCnt > 0)
        return;

    running = false;
    readPos = 0;
    writePos = 0;
    numElements = 0;
}

void codec_terminate()
{
    pthread_mutex_lock(&init_mutex);
    initCnt -= 1;
    pthread_mutex_unlock(&init_mutex);

    if (initCnt > 0)
        return;

    if (running)
        stopThread();
}

bool codec_startEncode(const pathId path)
{
    return startThread(path, encodeFunc, 1);
}

bool codec_startDecode(const pathId path, const uint8_t gain)
{
    return startThread(path, decodeFunc, gain);
}

void codec_preferProvider(const bool on)
{
    provPreferred = on;
}

void codec_blockProvider(const bool block)
{
    provBlocked = block;
}

bool codec_providerBlocked()
{
    return provBlocked;
}

void codec_stop(const pathId path)
{
    if (running == false)
        return;

    if (audioPath != path)
        return;

    stopThread();
}

void codec_getDiag(struct codecDiag *out)
{
    *out = diag;
}

bool codec_running()
{
#ifdef CONFIG_VOCODER_CODEC2
    if (provRun)
        return vocoder_running();
#endif
    return running;
}

bool codec_queueEmpty(const pathId path)
{
    if ((running == false) || (audioPath != path))
        return true;

#ifdef CONFIG_VOCODER_CODEC2
    if (provRun)
        return vocoder_queueEmpty(path);
#endif
    return numElements == 0;
}

int codec_popFrame(uint8_t *frame, const bool blocking)
{
    if (running == false)
        return -EPERM;

#ifdef CONFIG_VOCODER_CODEC2
    if (provRun)
        return vocoder_popFrame(frame, blocking);
#endif

    uint64_t element;

    // No data available and non-blocking call: just return false.
    if ((numElements == 0) && (blocking == false))
        return -EAGAIN;

    // Blocking call: wait until some data is pushed, or the codec thread has
    // stopped
    pthread_mutex_lock(&data_mutex);
    while ((numElements == 0) && running) {
        pthread_cond_wait(&wakeup_cond, &data_mutex);
    }

    if (numElements == 0) {
        pthread_mutex_unlock(&data_mutex);
        return -EPERM;
    }

    element = dataBuffer[readPos];
    readPos = (readPos + 1) % BUF_SIZE;
    numElements -= 1;
    pthread_mutex_unlock(&data_mutex);

    // Do memcpy after mutex unlock to reduce execution time spent inside the
    // critical section
    memcpy(frame, &element, 8);

    return 0;
}

int codec_pushFrame(const uint8_t *frame, const bool blocking)
{
    if (running == false)
        return -EPERM;

#ifdef CONFIG_VOCODER_CODEC2
    if (provRun)
        return vocoder_pushFrame(frame, blocking, 100);
#endif

    // Copy data to a temporary variable before mutex lock to reduce execution
    // time spent inside the critical section
    uint64_t element;
    memcpy(&element, frame, 8);

    // No space available and non-blocking call: return
    if ((numElements >= BUF_SIZE) && (blocking == false))
        return -EAGAIN;

    // Blocking call: wait until there is some free space, or the codec thread
    // has stopped
    pthread_mutex_lock(&data_mutex);
    while ((numElements >= BUF_SIZE) && running) {
        pthread_cond_wait(&wakeup_cond, &data_mutex);
    }

    if (numElements >= BUF_SIZE) {
        pthread_mutex_unlock(&data_mutex);
        return -EPERM;
    }

    // There is free space, push data into the queue
    dataBuffer[writePos] = element;
    writePos = (writePos + 1) % BUF_SIZE;
    numElements += 1;

    pthread_mutex_unlock(&data_mutex);
    return 0;
}

static void *encodeFunc(void *arg)
{
    streamId iStream;
    pathId iPath = *((pathId *)arg);
    struct CODEC2 *codec2;
    struct dcBlock dcBlock;

#if CONFIG_MIC_OVERSAMPLE > 1
    // Decimate through a low pass filter, so mic audio above 4 kHz does not
    // fold into the band. Set up first: the exit path terminates it.
    struct lowPassDecimator lowPass;
    if (dsp_lowPassInit(&lowPass, CONFIG_MIC_OVERSAMPLE) < 0)
        goto exit;
#endif

    // Allocate on the heap, as the stack isn't big enough for oversampling
    // above 2 or so.
    stream_sample_t *adcBuf = malloc(DMA_BUF_SAMPLES * CONFIG_MIC_OVERSAMPLE
                                     * sizeof(stream_sample_t));
    if (adcBuf == NULL)
        goto exit_free;

    iStream = audioStream_start(iPath, adcBuf,
                                DMA_BUF_SAMPLES * CONFIG_MIC_OVERSAMPLE,
                                8000 * CONFIG_MIC_OVERSAMPLE,
                                STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (iStream < 0)
        goto exit_free;

    dsp_resetState(dcBlock);
    codec2 = codec2_create(CODEC2_MODE_3200);

    while (reqStop == false) {
        // Invalid audio path, quit
        if (audioPath_getStatus(iPath) != PATH_OPEN)
            break;

        dataBlock_t audio = inputStream_getData(iStream);
        if (audio.data == NULL || audio.len == 0)
            break;

        // Each inputStream_getData call returns exactly
        // CODEC2_FRAME_SAMPLES * CONFIG_MIC_OVERSAMPLE raw samples
        // (one half of the double-buffered DMA transfer).  Decimate
        // by CONFIG_MIC_OVERSAMPLE.
        size_t outIdx = 0;
        for (size_t i = 0; i < audio.len; i++) {
            int16_t sample = audio.data[i];

#if CONFIG_MIC_OVERSAMPLE > 1
            if (!dsp_lowPassDecimate(&lowPass, &sample))
                continue;
#endif

            sample = dsp_dcBlockFilter(&dcBlock, sample);
            audio.data[outIdx++] = s16_mulSat(sample, CONFIG_MIC_GAIN);
        }

        // CODEC2 encodes 160 speech samples (20 ms), into 8 bytes: here we
        // write the new encoded data into a buffer of 16 bytes, writing the
        // first half and then the second one, sequentially.
        // Data ready flag is rised once all the 16 bytes contain new data.
        uint64_t frame = 0;
        codec2_encode(codec2, ((uint8_t *)&frame), audio.data);

        pthread_mutex_lock(&data_mutex);

        // If buffer is full erase the oldest frame
        if (numElements >= BUF_SIZE) {
            readPos = (readPos + 1) % BUF_SIZE;
        }

        dataBuffer[writePos] = frame;
        writePos = (writePos + 1) % BUF_SIZE;

        if (numElements == 0)
            pthread_cond_signal(&wakeup_cond);

        if (numElements < BUF_SIZE)
            numElements += 1;

        pthread_mutex_unlock(&data_mutex);
    }

    audioStream_terminate(iStream);
    codec2_destroy(codec2);

exit_free:
    free(adcBuf);
#if CONFIG_MIC_OVERSAMPLE > 1
    dsp_lowPassTerminate(&lowPass);
exit:
#endif

    // In case thread terminates due to invalid path or stream error, detach it
    // to ensure that its memory gets freed by the OS.
    if (reqStop == false) {
        diag.exits++;
        pthread_detach(pthread_self());
    }

    threadStopped();
    return NULL;
}

static void *decodeFunc(void *arg)
{
    streamId oStream;
    pathId oPath = *((pathId *)arg);
    int16_t audioBuf[DMA_BUF_SAMPLES];
    struct CODEC2 *codec2;

    // Open output stream
    memset(audioBuf, 0x00, DMA_BUF_SAMPLES * sizeof(stream_sample_t));
    oStream = audioStream_start(oPath, audioBuf, DMA_BUF_SAMPLES, 8000,
                                STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (oStream < 0) {
        diag.streamFails++;
        diag.streamErr = (int16_t)oStream;
        pthread_detach(pthread_self());
        threadStopped();
        return NULL;
    }

    codec2 = codec2_create(CODEC2_MODE_3200);
    if (codec2 == NULL) {
        diag.memFails++;
        audioStream_stop(oStream);
        pthread_detach(pthread_self());
        threadStopped();
        return NULL;
    }

    // Ensure that thread start is correctly synchronized with the output
    // stream to avoid having the decode function writing in a memory area
    // being read at the same time by the output stream system causing cracking
    // noises at speaker output. Behaviour observed on both Module17 and MD-UV380
    outputStream_sync(oStream, false);

    while (reqStop == false) {
        // Invalid path, quit
        if (audioPath_getStatus(oPath) != PATH_OPEN)
            break;

        // Try popping data from the queue
        uint64_t frame = 0;
        bool newData = false;

        pthread_mutex_lock(&data_mutex);

        if (numElements != 0) {
            frame = dataBuffer[readPos];
            readPos = (readPos + 1) % BUF_SIZE;
            if (numElements >= BUF_SIZE)
                pthread_cond_signal(&wakeup_cond);

            numElements -= 1;
            newData = true;
        }

        pthread_mutex_unlock(&data_mutex);

        stream_sample_t *audioBuf = outputStream_getIdleBuffer(oStream);
        if (audioBuf == NULL)
            break;

        if (newData) {
            codec2_decode(codec2, audioBuf, ((uint8_t *)&frame));

            if (decodeGain > 1) {
                for (size_t i = 0; i < CODEC2_FRAME_SAMPLES; i++)
                    audioBuf[i] = s16_mulSat(audioBuf[i], decodeGain);
            }

        } else {
            memset(audioBuf, 0x00, CODEC2_FRAME_SAMPLES * sizeof(int16_t));
        }

        outputStream_sync(oStream, true);
    }

    // Stop stream and wait until its effective termination
    audioStream_stop(oStream);
    codec2_destroy(codec2);

    // In case thread terminates due to invalid path or stream error, detach it
    // to ensure that its memory gets freed by the OS.
    if (reqStop == false) {
        diag.exits++;
        pthread_detach(pthread_self());
    }

    threadStopped();
    return NULL;
}

#ifdef CONFIG_VOCODER_CODEC2
/**
 * Start a session on the provider: its init() (on the ID-5100 a CFG of the
 * DSP's codec 4, which loads its overlay), then its codec thread.
 *
 * @return 0, or the error that sends the session to the MCU's Codec 2.
 */
static int provStart(const pathId path, const bool encode)
{
    const struct vocoder_ops *ops = vocoder_provider(VOCODER_CODEC2);
    if (ops == NULL)
        return -ENOTSUP;

    int ret = vocoder_init(ops);
    if (ret == 0)
        ret = encode ? vocoder_startEncode(path) : vocoder_startDecode(path);
    if (ret != 0) {
        vocoder_terminate();
        diag.provFails++;
        diag.provErr = (int16_t)ret;
        return ret;
    }

    diag.provStarts++;
    return 0;
}
#endif

static bool startThread(const pathId path, void *(*func)(void *),
                        const uint8_t gain)
{
    // Bad incoming path
    if (audioPath_getStatus(path) != PATH_OPEN)
        return false;

    // Handle access contention when starting the codec thread to ensure that
    // only one call at a time can effectively start the thread.
    pthread_mutex_lock(&init_mutex);
#ifdef CONFIG_VOCODER_CODEC2
    // The provider's thread ended by itself (its path closed): release it
    if (running && provRun && (vocoder_running() == false))
        stopThread();
#endif
    if (running) {
        // Same path as before, path open, codec already running: all good.
        if (path == audioPath) {
            pthread_mutex_unlock(&init_mutex);
            return true;
        }

        // New path takes over the current one only if it has an higher priority
        // or the current one is closed/suspended.
        pathInfo_t newPath = audioPath_getInfo(path);
        pathInfo_t curPath = audioPath_getInfo(audioPath);
        if ((curPath.status == PATH_OPEN) && (curPath.prio >= newPath.prio)) {
            diag.refused++;
            pthread_mutex_unlock(&init_mutex);
            return false;
        } else {
            stopThread();
        }
    }

#ifdef CONFIG_VOCODER_CODEC2
    // The provider first, if preferred; the MCU's codec when it fails
    if (provPreferred && (provBlocked == false)
        && (provStart(path, func == encodeFunc) == 0)) {
        running = true;
        provRun = true;
        audioPath = path;
        diag.starts++;
        pthread_mutex_unlock(&init_mutex);
        return true;
    }
#endif

    running = true;
    audioPath = path;
    decodeGain = gain;
    pthread_mutex_unlock(&init_mutex);

    readPos = 0;
    writePos = 0;
    numElements = 0;
    reqStop = false;

    pthread_attr_init(&codecAttr);

#if defined(_MIOSIX)
    // Set stack size of CODEC2 thread to 16kB.
    pthread_attr_setstacksize(&codecAttr, CODEC2_THREAD_STKSIZE);

    // Set priority of CODEC2 thread to the maximum one, the same of RTX thread.
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&codecAttr, &param);
#elif defined(__ZEPHYR__)
    // Allocate and set the stack for CODEC2 thread
    void *codec_thread_stack = malloc(CODEC2_THREAD_STKSIZE * sizeof(uint8_t));
    pthread_attr_setstack(&codecAttr, codec_thread_stack,
                          CODEC2_THREAD_STKSIZE);
#endif

    // Start thread. pthread_create() returns a positive error number: a thread
    // that could not be created must not leave the codec marked running.
    int ret = pthread_create(&codecThread, &codecAttr, func, &audioPath);
    if (ret != 0) {
        diag.threadFails++;
        running = false;
    } else {
        diag.starts++;
    }

    return running;
}

/**
 * Mark the codec thread as stopped and wake a caller waiting on its queue,
 * which would otherwise wait forever if the thread ends on its own.
 */
static void threadStopped()
{
    pthread_mutex_lock(&data_mutex);
    running = false;
    pthread_cond_broadcast(&wakeup_cond);
    pthread_mutex_unlock(&data_mutex);
}

static void stopThread()
{
    diag.stops++;
#ifdef CONFIG_VOCODER_CODEC2
    if (provRun) {
        vocoder_stop(audioPath);
        vocoder_terminate();
        provRun = false;
        running = false;
        return;
    }
#endif
    reqStop = true;
    pthread_join(codecThread, NULL);
    running = false;

#ifdef __ZEPHYR__
    void *addr;
    size_t size;

    pthread_attr_getstack(&codecAttr, &addr, &size);
    free(addr);
#endif
}
