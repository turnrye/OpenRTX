/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The PA keyed around each DMR burst while transmitting: TX_MUTE (the
 * R2A20169's channel 11) ramped up in the guard before a burst and down in
 * the one after, at the times the DSP gives (OP_PHY_TX_BURST, protocol
 * 0.9). A 10 kHz tick on CMT1 runs the edges while armed, so a ramp's
 * steps are interrupts of a few us each and the DSP link's receive is
 * never held off for the length of a ramp.
 */
#ifndef ID5100_PA_KEYER_H
#define ID5100_PA_KEYER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The tick, us: the edges' resolution */
#define PAK_TICK_US 100u

/** Edges queued at most: two bursts' ramps of 16 steps */
#define PAK_EVENTS 64u

/** The keyer's counters. */
struct paKeyerStats {
    uint32_t bursts;   ///< Bursts keyed
    uint32_t edges;    ///< TX_MUTE writes
    uint32_t late;     ///< Bursts whose ramp up had to start at once
    uint32_t dropped;  ///< Edges that found the queue full
    uint32_t ticks;    ///< Ticks while armed
    uint16_t pending;  ///< Edges queued
    bool armed;        ///< The tick runs
};

/**
 * Arm: the PA off now (TX_MUTE 0x00), the tick running, the edges' queue
 * taken from the heap. Thread context, once keyed.
 *
 * @param steps: TX_MUTE writes per ramp, 1 (a step) to 16.
 * @param us: a ramp's length, first write to last.
 * @return false if the heap had no room: not armed.
 */
bool paKeyer_arm(uint8_t steps, uint16_t us);

/**
 * Disarm: the tick stopped, the edges still queued dropped, their queue
 * back to the heap, the PA off.
 * Thread context, before the unkey.
 */
void paKeyer_disarm(void);

/**
 * Key the PA around a burst: on before it, off after. Interrupt context
 * (the DSP link's receive) or with interrupts masked.
 *
 * @param inUs: us from now to the burst's start on air.
 * @param lenUs: its length on air.
 */
void paKeyer_burst(uint32_t inUs, uint32_t lenUs);

/**
 * @param out: the counters, copied.
 */
void paKeyer_stats(struct paKeyerStats *out);

#ifdef __cplusplus
}
#endif

#endif /* ID5100_PA_KEYER_H */
