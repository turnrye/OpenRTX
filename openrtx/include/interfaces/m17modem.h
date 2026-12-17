/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef M17MODEM_H
#define M17MODEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * An M17 physical layer outside the MCU that frames what it receives
 * itself: it finds the syncwords and sends each 40 ms frame as soft
 * symbols, with the syncword it found in place of the syncword symbols.
 * This is how the DSP of the ID-5100 receives M17 (its message 0x71).
 *
 * M17::FrameSymbolSource turns these frames back into a symbol stream for
 * the modem engine (interfaces/symbolmodem.h), which then runs the M17
 * frame layer as it does on a local baseband. Transmitting needs no frame
 * level: such a modem takes symbols, through struct symbol_sink_ops.
 */

/** Payload symbols of a frame, the syncword left out. */
#define M17_MODEM_SYMBOLS 184

/** Soft value of a +3 symbol; a +1 symbol is a third of it. */
#define M17_MODEM_SOFT_OUTER 96

/** Quality of a frame of noise; 0 is a clean frame. */
#define M17_MODEM_QUALITY_NOISE 32

/**
 * Syncword a received frame started with.
 */
enum m17ModemSync {
    M17_MODEM_SYNC_NONE = 0,   ///< None where one was due; the lock holds
    M17_MODEM_SYNC_LSF = 1,    ///< Link setup frame
    M17_MODEM_SYNC_STREAM = 2, ///< Stream frame
    M17_MODEM_SYNC_PACKET = 3, ///< Packet frame
    M17_MODEM_SYNC_BERT = 4,   ///< BERT frame
    M17_MODEM_SYNC_EOT = 5,    ///< End of transmission: no symbols, unlocked
    M17_MODEM_SYNC_LOST = 6,   ///< Lock lost on missed syncwords: no symbols
};

/**
 * A received frame.
 */
struct m17ModemFrame {
    uint8_t sync;    ///< enum m17ModemSync
    uint8_t guess;   ///< M17_MODEM_SYNC_NONE: the nearer of stream and
                     ///< packet, or M17_MODEM_SYNC_NONE if unknown
    bool newLock;    ///< First frame of a lock: reset the frame decoder
    uint8_t quality; ///< Mean symbol distance from its level: 0 clean, 32 noise
    uint8_t nsym;    ///< Symbols, M17_MODEM_SYMBOLS or 0
    int8_t symbols[M17_MODEM_SYMBOLS]; ///< +3 at M17_MODEM_SOFT_OUTER
};

/**
 * The receive side of such a modem. The functions are called from the
 * thread running the demodulator.
 */
struct m17modem_ops {
    /**
     * Start the modem receiving. Starting a modem already started does
     * nothing.
     *
     * @param priv: transport private data.
     * @return zero on success, -ENODEV if there is no modem or another
     * negative error code if it could not be started.
     */
    int (*start)(void *priv);

    /**
     * Stop receiving. Frames not yet taken are dropped.
     *
     * @param priv: transport private data.
     */
    void (*stop)(void *priv);

    /**
     * Take the oldest received frame, waiting for one at most waitMs.
     *
     * @param priv: transport private data.
     * @param frame: filled with the frame.
     * @param waitMs: longest wait, in ms.
     * @return zero on success, -EAGAIN if no frame came or -ENODEV if the
     * modem is not running.
     */
    int (*receive)(void *priv, struct m17ModemFrame *frame, uint32_t waitMs);
};

#ifdef __cplusplus
}
#endif

#endif /* M17MODEM_H */
