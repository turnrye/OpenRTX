/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Voice prompts over the head <-> main link (ID5100_PORT_VOICE): the head
 * runs OpenRTX's prompt engine on its own copy of the prompt data and sends
 * the Codec 2 frames it would have decoded; the main decodes and plays them
 * through the DSP. 400 bytes a second of 3200 bit/s frames fit the 38400
 * baud link, where 8 kHz PCM would not (beeps-voice-prompts-plan.md).
 *
 * Payload: [cmd][seq][n x 8-byte Codec 2 3200 frames]. seq counts DATA
 * messages from START, so the main sees a lost one.
 */
#ifndef ID5100_VOICE_LINK_H
#define ID5100_VOICE_LINK_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define VOICE_LINK_FRAME 8 /* bytes of one Codec 2 3200 frame, 20 ms */
#define VOICE_LINK_BATCH 2 /* frames per DATA message: 40 ms */
#define VOICE_LINK_HDR 2
#define VOICE_LINK_MAX (VOICE_LINK_HDR + VOICE_LINK_BATCH * VOICE_LINK_FRAME)

enum voiceLinkCmd {
    VOICE_LINK_START = 1, /* a new prompt sequence: drop anything queued */
    VOICE_LINK_DATA = 2,  /* frames to play */
    VOICE_LINK_END = 3,   /* no more frames: play out what is queued */
};

/**
 * Build a message.
 *
 * @param out: room for VOICE_LINK_MAX bytes.
 * @param cmd: VOICE_LINK_*.
 * @param seq: the DATA message count.
 * @param frames: n frames, back to back (DATA only).
 * @param n: frames, at most VOICE_LINK_BATCH.
 * @return the payload length, 0 if n is too large.
 */
static inline size_t voiceLink_build(uint8_t *out, uint8_t cmd, uint8_t seq,
                                     const uint8_t *frames, size_t n)
{
    if (n > VOICE_LINK_BATCH)
        return 0;

    out[0] = cmd;
    out[1] = seq;
    if (n > 0)
        memcpy(&out[VOICE_LINK_HDR], frames, n * VOICE_LINK_FRAME);

    return VOICE_LINK_HDR + n * VOICE_LINK_FRAME;
}

/**
 * Read a message.
 *
 * @param in: the payload.
 * @param len: its length.
 * @param cmd: set to the command.
 * @param seq: set to its sequence number.
 * @return the frames it carries (at in + VOICE_LINK_HDR), or -1 if it is
 * malformed.
 */
static inline int voiceLink_parse(const uint8_t *in, size_t len, uint8_t *cmd,
                                  uint8_t *seq)
{
    if (len < VOICE_LINK_HDR)
        return -1;

    const size_t body = len - VOICE_LINK_HDR;
    if (((body % VOICE_LINK_FRAME) != 0)
        || (body > VOICE_LINK_BATCH * VOICE_LINK_FRAME))
        return -1;

    *cmd = in[0];
    *seq = in[1];
    if ((in[0] < VOICE_LINK_START) || (in[0] > VOICE_LINK_END))
        return -1;
    if ((in[0] != VOICE_LINK_DATA) && (body != 0))
        return -1;

    return (int)(body / VOICE_LINK_FRAME);
}

#endif /* ID5100_VOICE_LINK_H */
