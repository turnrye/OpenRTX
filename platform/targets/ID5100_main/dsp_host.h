/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The C5517 DSP of the ID-5100 main unit, over SCI3: the stock firmware's
 * bring-up, status and announcer beep. Target code, not a portable driver
 * -- the frame format, the byte-exact ROM tables and the port writes all
 * come from the stock MAIN image (see dsp_host.md for the sources).
 */
#ifndef ID5100_DSP_HOST_H
#define ID5100_DSP_HOST_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The stock announcer level table is indexed 0..9 (-7..+2 dB); 7 is the
 *  power-on value stock resets to after every announcement (0x00). */
#define DSP_BEEP_LEVEL_DEFAULT 7u

/** The beep's pacing and handshake bounds, in ms. */
#define DSP_BEEP_FRAME_GAP_MS 10
#define DSP_BEEP_BUSY_TIMEOUT_MS 1000

/** The last accepted frame plus counters, for the console. Torn reads are
 *  possible (the SCI3 interrupt updates it): diagnostics only. */
struct dspDiag {
    uint8_t started;       /* the bring-up ran */
    uint8_t present;       /* alive: the hello was answered */
    uint8_t ready;         /* the hello reply arrived (stock's 0x14159) */
    uint8_t status;        /* the last 0x02 frame's first payload byte */
    uint8_t lastStatus[4]; /* that frame, LEN..payload */
    uint8_t beepState;     /* the beep sequencer's state, 0 = idle */
    uint8_t beepLevel;     /* the level the running beep was armed at */
    uint8_t linkActive;    /* a burst owns SCI3 */
    uint8_t dspReq;        /* DSP_REQ seen, not yet serviced */
    uint16_t txFrames;     /* frames staged to the wire */
    uint16_t rxFrames;     /* hello replies and status frames accepted */
    uint16_t rxOther;      /* well-formed frames outside the whitelist */
    uint16_t resyncs;      /* framing anomalies (bad LEN, missing FF) */
    uint16_t beepsDone;    /* beep sequences completed */
    uint16_t beepsAbort;   /* aborted: no progress or the busy timed out */
    uint16_t resets;       /* bring-ups completed (dsp reset waits on it) */
    uint16_t reqEdges;     /* DSP_REQ edges since the bring-up */
    uint16_t rxBytes;      /* bytes received that were not the 0xFF filler */
    uint16_t bootMs;       /* the reset-to-hello wait of the last bring-up */
};

/**
 * Power-on bring-up, stock FUN_fff62e9b's sequence: DSP_PD release, DSP
 * reset assert, IRQ3 enable, reset release, 410 ms of C5517 self-boot,
 * then the hello frame; SCI3 is set up at the start of each burst, as
 * stock does. A reply later than the first window still counts: the poll
 * keeps serving the DSP and sends stock's two parameter blocks when it
 * lands. With no DSP it costs under a second and the radio runs on. One
 * thread at a time: Radio::init at boot, and the housekeeping poll for a
 * requested re-run.
 *
 * @return true when the DSP answered the hello within the first window.
 */
bool dspHost_start(void);

/**
 * Arm the stock beep: the announcer level frame, the 38 AMBE clip frames
 * paced by dspHost_poll, the announce-busy handshake, then the level back
 * to stock's default. Any thread may arm; the poll runs it.
 *
 * @param level: announcer level, 0..9 (the stock table's index).
 * @return false when the DSP is not present or a beep is already active.
 */
bool dspHost_beep(uint8_t level);

/**
 * The 10 ms pacer, from the radio housekeeping thread: services a pending
 * DSP_REQ with a filler burst and advances the beep sequence one frame.
 * Never blocks.
 */
void dspHost_poll(void);

/**
 * Set the wait between the DSP's reset release and the hello, for the
 * bench: the next bring-up uses it.
 *
 * @param ms: the wait in milliseconds.
 */
void dspHost_setBootMs(uint16_t ms);

/**
 * Clock n filler bytes to the DSP in one burst, for the bench.
 *
 * @param n: bytes, at most 20.
 * @return false while a burst is in flight.
 */
bool dspHost_clock(uint8_t n);

/**
 * The first wire bytes received since the last call or bring-up, as they
 * came (not bit-reversed), for the bench.
 *
 * @param out: filled with the bytes.
 * @param max: room in out.
 * @return how many.
 */
uint8_t dspHost_rawRx(uint8_t *out, uint8_t max);

/**
 * Hold the DSP in reset, or release it to boot again, for the bench: held,
 * its SPI pins let go of the boot flash, which a programmer can then reach
 * with the radio on. The release is a dspHost_requestReset().
 *
 * @param hold: true to hold it in reset.
 */
void dspHost_holdReset(bool hold);

/**
 * Ask the housekeeping thread to re-run the bring-up (the console's
 * "dsp reset": it must not race the beep sequencer).
 */
void dspHost_requestReset(void);

/** True once the DSP answered the hello, as stock tests it. */
bool dspHost_present(void);

/**
 * The last 0x02 status byte: bit 7 playback busy, bit 6 announce busy.
 */
uint8_t dspHost_status(void);

/**
 * One RXI3 byte, the raw wire byte: bit-reverse it, feed the frame parser,
 * pick the next byte to clock (the burst engine). Called from the SCI
 * driver's receive hook, interrupt context.
 *
 * @param c: the byte SCI3 received.
 */
void dspHost_rxIsr(uint8_t c);

/**
 * A snapshot for the console.
 *
 * @param out: filled with the current counters and state.
 */
void dspHost_diag(struct dspDiag *out);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_DSP_HOST_H */
