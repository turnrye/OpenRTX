/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The main's half of the voice prompts (voice_link.h): the head's Codec 2
 * frames, decoded by the codec and played through the DSP. Built with
 * CONFIG_ID5100_VOICE only; elsewhere the messages are dropped.
 */
#ifndef ID5100_VOICE_MAIN_H
#define ID5100_VOICE_MAIN_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Counters for the console. */
struct voiceMainDiag {
    uint16_t prompts; /* START messages */
    uint16_t frames;  /* frames received */
    uint16_t drops;   /* frames dropped: queue full or no prompt */
    uint16_t gaps;    /* DATA messages lost (sequence) */
    uint8_t state;    /* 0 idle, 1 playing, 2 ending */
    uint8_t queued;   /* frames waiting for the decoder */
};

/**
 * A message on ID5100_PORT_VOICE, from the peer thread.
 *
 * @param payload: the message.
 * @param len: its length.
 */
void voiceMain_onFrame(const uint8_t *payload, size_t len);

/**
 * Feed the decoder and end finished prompts; from the peer thread's poll.
 *
 * @param transmitting: the radio is keyed: a prompt stops.
 */
void voiceMain_poll(bool transmitting);

/**
 * @param out: filled with the counters.
 */
void voiceMain_diag(struct voiceMainDiag *out);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_VOICE_MAIN_H */
