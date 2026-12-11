/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <openacelp.h>
#include <cstdlib>
#include <cstring>
#include <memory>
#include "core/audio_stream.h"
#include "core/mic_frame.h"
#include "core/threads.h"
#include "hwconfig.h"
#include "protocols/TETRA/Speech.hpp"

#ifndef CONFIG_MIC_OVERSAMPLE
#define CONFIG_MIC_OVERSAMPLE 1
#endif

using namespace TETRA;

constexpr size_t Speech::FRAME_BITS;
constexpr size_t Speech::FRAME_SAMPLES;
constexpr size_t Speech::QUEUE_DEPTH;
constexpr size_t Speech::PREBUFFER;
constexpr size_t Speech::CONCEAL_MAX;
constexpr size_t Speech::STREAM_SAMPLES;
constexpr uint32_t Speech::SAMPLE_RATE;

static_assert(Speech::FRAME_BITS == OA_FRAME_BITS, "Frame size mismatch");
static_assert(Speech::FRAME_SAMPLES == OA_FRAME_SAMPLES, "Frame mismatch");

Speech::Speech() :
    queue(), stats(), thread(), attr(), readPos(0), count(0), audioPath(-1),
    isRunning(false), reqStop(false), ended(false), joinable(false)
{
    pthread_mutex_init(&mutex, nullptr);
    pthread_cond_init(&wakeup, nullptr);
}

Speech::~Speech()
{
    stop();
    pthread_cond_destroy(&wakeup);
    pthread_mutex_destroy(&mutex);
}

bool Speech::startDecode(const pathId path)
{
    return start(path, decodeFunc);
}

bool Speech::startEncode(const pathId path)
{
    return start(path, encodeFunc);
}

void Speech::stop()
{
    if (joinable == false)
        return;

    // Wake a reader waiting for a frame
    pthread_mutex_lock(&mutex);
    reqStop = true;
    pthread_cond_broadcast(&wakeup);
    pthread_mutex_unlock(&mutex);

    pthread_join(thread, nullptr);
    joinable = false;
    isRunning = false;

#ifdef __ZEPHYR__
    void *addr;
    size_t size;

    pthread_attr_getstack(&attr, &addr, &size);
    free(addr);
#endif
}

bool Speech::pushFrame(const uint8_t *bits, const bool bad)
{
    Frame frame;
    memcpy(frame.bits.data(), bits, FRAME_BITS);
    frame.bad = bad;
    ended = false;

    if (add(frame, false))
        return true;

    stats.dropped += 1;
    return false;
}

void Speech::finish()
{
    ended = true;
}

bool Speech::popFrame(uint8_t *bits)
{
    Frame frame;

    pthread_mutex_lock(&mutex);
    while ((count == 0) && isRunning && (reqStop == false))
        pthread_cond_wait(&wakeup, &mutex);
    pthread_mutex_unlock(&mutex);

    if (take(frame) == false)
        return false;

    memcpy(bits, frame.bits.data(), FRAME_BITS);
    return true;
}

bool Speech::popFrames(uint8_t *bits, const size_t frames)
{
    // The only reader: what waits now is still there when it is taken
    if (waiting() < frames)
        return false;

    Frame frame;
    for (size_t i = 0; i < frames; i++) {
        take(frame);
        memcpy(&bits[i * FRAME_BITS], frame.bits.data(), FRAME_BITS);
    }

    return true;
}

bool Speech::queueEmpty()
{
    return waiting() == 0;
}

bool Speech::start(const pathId path, void *(*func)(void *))
{
    if (audioPath_getStatus(path) != PATH_OPEN)
        return false;

    if (isRunning && (path == audioPath))
        return true;

    stop();

    audioPath = path;
    readPos = 0;
    count = 0;
    reqStop = false;
    ended = false;
    isRunning = true;

    pthread_attr_init(&attr);

#if defined(_MIOSIX)
    pthread_attr_setstacksize(&attr, TETRA_THREAD_STKSIZE);

    // Same priority as the RTX thread
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&attr, &param);
#elif defined(__ZEPHYR__)
    void *stack = malloc(TETRA_THREAD_STKSIZE);
    pthread_attr_setstack(&attr, stack, TETRA_THREAD_STKSIZE);
#endif

    if (pthread_create(&thread, &attr, func, this) != 0) {
        isRunning = false;
        return false;
    }

    joinable = true;
    return true;
}

bool Speech::take(Frame &frame)
{
    bool taken = false;

    pthread_mutex_lock(&mutex);
    if (count != 0) {
        frame = queue[readPos];
        readPos = (readPos + 1) % QUEUE_DEPTH;
        count -= 1;
        taken = true;
    }
    pthread_mutex_unlock(&mutex);

    return taken;
}

bool Speech::add(const Frame &frame, const bool replace)
{
    bool added = false;

    pthread_mutex_lock(&mutex);
    if ((count >= QUEUE_DEPTH) && replace) {
        readPos = (readPos + 1) % QUEUE_DEPTH;
        count -= 1;
    }

    if (count < QUEUE_DEPTH) {
        queue[(readPos + count) % QUEUE_DEPTH] = frame;
        count += 1;
        added = true;
        pthread_cond_signal(&wakeup);
    }
    pthread_mutex_unlock(&mutex);

    return added;
}

size_t Speech::waiting()
{
    pthread_mutex_lock(&mutex);
    const size_t frames = count;
    pthread_mutex_unlock(&mutex);

    return frames;
}

void *Speech::decodeFunc(void *arg)
{
    Speech *self = static_cast<Speech *>(arg);
    stream_sample_t buffer[STREAM_SAMPLES] = {};
    oa_dec_t decoder;
    bool playing = false;
    size_t concealed = 0;

    oa_dec_init(&decoder, &oa_tables_tetra);

    streamId stream = audioStream_start(self->audioPath, buffer, STREAM_SAMPLES,
                                        SAMPLE_RATE,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        self->isRunning = false;
        return nullptr;
    }

    // Synchronise with the stream before writing the first buffer, so as
    // not to write the half being played
    outputStream_sync(stream, false);

    while (self->reqStop == false) {
        if (audioPath_getStatus(self->audioPath) != PATH_OPEN)
            break;

        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == nullptr)
            break;

        // The slots of a call come in pairs of frames with a gap at each
        // multiframe: play only once a few frames wait, or once the call
        // ended and no more will come
        const size_t waiting = self->waiting();
        if ((playing == false)
            && ((waiting >= PREBUFFER) || (self->ended && (waiting != 0)))) {
            playing = true;
            concealed = 0;
        }

        Frame frame = {};
        if (playing && self->take(frame)) {
            oa_dec_frame(&decoder, frame.bits.data(), frame.bad ? 1 : 0, out);
            self->stats.played += 1;
            concealed = 0;
        } else if (playing && (self->ended == false)
                   && (concealed < CONCEAL_MAX)) {
            // A frame late or lost in a call: after the end none is missing
            oa_dec_frame(&decoder, frame.bits.data(), 1, out);
            self->stats.concealed += 1;
            concealed += 1;
        } else {
            memset(out, 0, FRAME_SAMPLES * sizeof(stream_sample_t));
            self->stats.silence += 1;
            playing = false;
        }

        outputStream_sync(stream, true);
    }

    audioStream_stop(stream);
    self->isRunning = false;

    return nullptr;
}

void *Speech::encodeFunc(void *arg)
{
    Speech *self = static_cast<Speech *>(arg);
    static constexpr size_t RAW_SAMPLES = STREAM_SAMPLES
                                        * CONFIG_MIC_OVERSAMPLE;
    struct micFrameState mic;
    streamId stream = -1;

    // On the heap: the encoder's state is too large for the stack
    auto encoder = std::make_unique<oa_enc_t>();
    auto raw = std::make_unique<stream_sample_t[]>(RAW_SAMPLES);
    oa_enc_init(encoder.get(), &oa_tables_tetra);

    if (micFrame_init(&mic) == 0) {
        stream = audioStream_start(self->audioPath, raw.get(), RAW_SAMPLES,
                                   SAMPLE_RATE * CONFIG_MIC_OVERSAMPLE,
                                   STREAM_INPUT | BUF_CIRC_DOUBLE);
    }

    while ((stream >= 0) && (self->reqStop == false)) {
        if (audioPath_getStatus(self->audioPath) != PATH_OPEN)
            break;

        dataBlock_t audio = inputStream_getData(stream);
        if ((audio.data == nullptr) || (audio.len == 0))
            break;

        // One half of the double buffer is one frame once conditioned
        micFrame_condition(&mic, audio.data, audio.len);

        Frame frame;
        frame.bad = false;
        oa_enc_frame(encoder.get(), audio.data, frame.bits.data());
        self->add(frame, true);
    }

    if (stream >= 0)
        audioStream_terminate(stream);
    micFrame_terminate(&mic);

    // Wake a reader: there will be no more frames
    pthread_mutex_lock(&self->mutex);
    self->isRunning = false;
    pthread_cond_broadcast(&self->wakeup);
    pthread_mutex_unlock(&self->mutex);

    return nullptr;
}
