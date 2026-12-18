/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ID5100_PORTS_H
#define ID5100_PORTS_H

#include "core/peer.h"

/**
 * The ID-5100's own ports on the head <-> main link, beside core/peer's.
 */
enum id5100Port {
    /**
     * Restart into Icom's update loader, empty. Main to head: the head
     * jumps to its loader, to be updated through the main or its cable.
     * Head to main: the main restarts into its loader (Settings > Restart
     * into Loader).
     */
    ID5100_PORT_LOADER = PEER_PORT_TARGET,

    /**
     * Head to main, debug heads only: the UI loop's timing over the last
     * second (core/ui_stats.h). The main ignores it; a PC playing the main
     * (scripts/id5100_peer.py play-main --stats) prints it.
     */
    ID5100_PORT_DEBUG_STATS = PEER_PORT_TARGET + 1,

    /**
     * Main to head, debug heads only: press the touch panel at
     * `x u16, y u16, hold_ms u16`, little-endian, then release it.
     */
    ID5100_PORT_DEBUG_TAP = PEER_PORT_TARGET + 2,

    /**
     * Head to main: the UI's beep, `freq u16, ms u16` little-endian: the
     * tone in Hz, 0 to stop, at the head's clock in ms (16 bits). The main
     * plays it through the DSP, the speaker's only source, keeping the
     * head's timing whatever the link's delays.
     */
    ID5100_PORT_BEEP = PEER_PORT_TARGET + 3,

    /**
     * Head to main: voice prompts, `cmd u8, seq u8, Codec 2 3200 frames`
     * (voice_link.h). The head's prompt engine sends the frames it would
     * decode; the main decodes and plays them through the DSP.
     */
    ID5100_PORT_VOICE = PEER_PORT_TARGET + 4,
};

#endif // ID5100_PORTS_H
