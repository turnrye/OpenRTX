/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Voice prompts on the main: the head's Codec 2 frames (voice_link.h) are
 * queued here, pushed into the codec's decoder over the prompt's audio path
 * (SOURCE_MCU to SINK_SPK, PRIO_PROMPT, as core/voicePrompts.c opens it),
 * and the decoder's samples reach the speaker through the DSP's player
 * (audio_ID5100.cpp).
 */
#include <stdbool.h>
#include <string.h>
#include "core/audio_codec.h"
#include "core/audio_path.h"
#include "interfaces/delays.h"
#include "voice_link.h"
#include "voice_main.h"

#define QUEUE 32      /* frames: 640 ms, three times the head's lead */
#define STALL_MS 1000 /* no frame for this long: the head's END was lost */

enum { VM_IDLE, VM_PLAY, VM_ENDING };

static uint8_t queue[QUEUE][VOICE_LINK_FRAME];
static volatile uint8_t qHead, qTail; /* both on the peer thread */
static uint8_t state;
static uint8_t nextSeq;
static pathId path;
static bool started;     /* the decoder runs on our path */
static struct voiceMainDiag diag;
static long long lastAt; /* the last message, ms */

static uint8_t queued(void)
{
    return (uint8_t)((qHead - qTail) % QUEUE);
}

/** Stop the decoder and give the speaker back. */
static void finish(void)
{
    if (started)
        codec_stop(path);
    if (audioPath_getStatus(path) != PATH_CLOSED)
        audioPath_release(path);
    started = false;
    qTail = qHead;
    state = VM_IDLE;
}

void voiceMain_onFrame(const uint8_t *payload, size_t len)
{
    uint8_t cmd, seq;
    const int n = voiceLink_parse(payload, len, &cmd, &seq);

    if (n < 0)
        return;

    lastAt = getTick();

    switch (cmd) {
        case VOICE_LINK_START:
            /* A new sequence supersedes whatever is still queued */
            qTail = qHead;
            nextSeq = 0;
            state = VM_PLAY;
            diag.prompts++;
            break;

        case VOICE_LINK_DATA:
            if (state == VM_IDLE) {
                diag.drops = (uint16_t)(diag.drops + n);
                break;
            }
            if (seq != nextSeq)
                diag.gaps++;
            nextSeq = (uint8_t)(seq + 1u);
            for (int i = 0; i < n; i++) {
                diag.frames++;
                if (queued() == QUEUE - 1) {
                    diag.drops++;
                    continue;
                }
                memcpy(queue[qHead],
                       &payload[VOICE_LINK_HDR + i * VOICE_LINK_FRAME],
                       VOICE_LINK_FRAME);
                qHead = (uint8_t)((qHead + 1u) % QUEUE);
            }
            break;

        case VOICE_LINK_END:
            if (state == VM_PLAY)
                state = VM_ENDING;
            break;

        default:
            break;
    }
}

void voiceMain_poll(bool transmitting)
{
    if (state == VM_IDLE)
        return;

    /* Keyed: no prompt over a transmission (core/voicePrompts.c stops on
     * PTT too) */
    if (transmitting) {
        finish();
        return;
    }

    /* A prompt holds the speaker over the RX priority (M17 voice): never
     * for longer than its frames keep coming */
    if ((queued() == 0) && (getTick() - lastAt > STALL_MS)) {
        finish();
        return;
    }

    if (!started) {
        if (audioPath_getStatus(path) == PATH_CLOSED)
            path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
        if (audioPath_getStatus(path) != PATH_OPEN) {
            /* A higher priority holds the speaker: the prompt is lost */
            if (state == VM_ENDING)
                finish();
            return;
        }
        started = codec_startDecode(path, 1);
        if (!started)
            return;
    }

    while ((queued() != 0) && (codec_pushFrame(queue[qTail], false) == 0))
        qTail = (uint8_t)((qTail + 1u) % QUEUE);

    /* The decoder stopped under us: another stream took it */
    if (!codec_running()) {
        finish();
        return;
    }

    if ((state == VM_ENDING) && (queued() == 0) && codec_queueEmpty(path))
        finish();
}

void voiceMain_diag(struct voiceMainDiag *out)
{
    *out = diag;
    out->state = state;
    out->queued = queued();
}
