/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * core/audio_codec.h on the ID-5100 head: the head has no audio of its own
 * (the speaker hangs off the main's DSP), so its decoder is the main's. The
 * voice prompt engine pushes Codec 2 frames here as on any radio; they go
 * to the main over ID5100_PORT_VOICE (voice_link.h), paced at the frame
 * rate plus a lead, which the main's queue absorbs. The head encodes
 * nothing: M17 transmit runs on the main.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include "core/audio_codec.h"
#include "core/peer.h"
#include "interfaces/delays.h"
#include "id5100_ports.h"
#include "voice_link.h"

#define FRAME_MS 20
#define LEAD_FRAMES 10 /* 200 ms ahead of real time */

static bool running;
static bool startPending; /* START not queued yet: the outbox was full */
static long long startAt;
static uint32_t pushed;
static uint8_t seq;
static uint8_t batch[VOICE_LINK_BATCH * VOICE_LINK_FRAME];
static uint8_t nbatch;

/** Queue a message for the main; false if the outbox is full. */
static bool sendCmd(uint8_t cmd, const uint8_t *frames, size_t n)
{
    uint8_t msg[VOICE_LINK_MAX];
    const size_t len = voiceLink_build(msg, cmd, seq, frames, n);

    return (len != 0) && (peer_sendTarget(ID5100_PORT_VOICE, msg, len) == 0);
}

/** Send the batch, START first if it is still owed. */
static bool flush(void)
{
    if (startPending) {
        if (!sendCmd(VOICE_LINK_START, NULL, 0))
            return false;
        startPending = false;
    }
    if (nbatch == 0)
        return true;
    if (!sendCmd(VOICE_LINK_DATA, batch, nbatch))
        return false;

    seq++;
    nbatch = 0;
    return true;
}

void codec_init()
{
}

void codec_terminate()
{
    running = false;
}

bool codec_startEncode(const pathId path)
{
    (void)path;
    return false;
}

bool codec_startDecode(const pathId path, const uint8_t gain)
{
    (void)path;
    (void)gain;

    running = true;
    startPending = true;
    startAt = getTick();
    pushed = 0;
    seq = 0;
    nbatch = 0;
    (void)flush();
    return true;
}

void codec_stop(const pathId path)
{
    (void)path;
    if (!running)
        return;

    /* What is left, then the end: the main plays its queue out. A full
     * outbox loses the tail, and the main ends the prompt on its own */
    (void)flush();
    (void)sendCmd(VOICE_LINK_END, NULL, 0);
    running = false;
}

bool codec_running()
{
    return running;
}

bool codec_queueEmpty(const pathId path)
{
    (void)path;
    return nbatch == 0;
}

int codec_popFrame(uint8_t *frame, const bool blocking)
{
    (void)frame;
    (void)blocking;
    return -EPERM;
}

int codec_pushFrame(const uint8_t *frame, const bool blocking)
{
    (void)blocking;
    if (!running)
        return -EPERM;

    /* Real time plus the lead: the prompt engine retries on its next tick */
    const uint32_t due = (uint32_t)((getTick() - startAt) / FRAME_MS);
    if (pushed >= due + LEAD_FRAMES)
        return -EAGAIN;
    if ((nbatch == VOICE_LINK_BATCH) && !flush())
        return -EAGAIN;

    for (unsigned i = 0; i < VOICE_LINK_FRAME; i++)
        batch[nbatch * VOICE_LINK_FRAME + i] = frame[i];
    nbatch++;
    pushed++;
    if (nbatch == VOICE_LINK_BATCH)
        (void)flush();

    return 0;
}
