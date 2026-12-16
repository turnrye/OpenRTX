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
 * M17 physical layer outside the MCU, for the targets defining
 * CONFIG_M17_REMOTE_MODEM: a coprocessor demodulates and modulates, the M17
 * OpMode runs the frame layer.
 *
 * Received frames arrive as soft symbols, one frame per 40 ms while the modem
 * holds a lock, with the syncword it found in place of the syncword symbols.
 * Frames to transmit go out as symbols, two bits each in the order of the M17
 * frame bytes. The driver owns the link to the modem. Only m17modem_drain()
 * waits for the modem; the others return at once or after the few
 * milliseconds a message to the modem takes, so that they can be called from
 * the rtx thread.
 */

/** Payload symbols of a frame, the syncword left out. */
#define M17_MODEM_SYMBOLS 184

/** Soft value of a +3 symbol; a +1 symbol is a third of it. */
#define M17_MODEM_SOFT_OUTER 96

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
 * Check that the modem is there and can run M17.
 *
 * @return true if it can.
 */
bool m17modem_available(void);

/**
 * Start the modem: it receives and accepts symbols to transmit. Starting a
 * modem already started does nothing.
 *
 * @return zero on success, -ENODEV if there is no modem or another negative
 * error code if it could not be started.
 */
int m17modem_start(void);

/**
 * Stop the modem. Frames not yet taken are dropped.
 */
void m17modem_stop(void);

/**
 * Take the oldest received frame.
 *
 * @param frame: filled with the frame.
 * @return zero on success, -EAGAIN if no frame is waiting or -ENODEV if the
 * modem is not running.
 */
int m17modem_receive(struct m17ModemFrame *frame);

/**
 * Queue symbols to transmit, two bits each, most significant first: 01 is +3,
 * 00 +1, 10 -1 and 11 -3, as in the bytes of an M17 frame.
 *
 * @param dibits: the symbols, four per byte.
 * @param nsym: number of symbols, at most 255.
 * @return zero on success, -EAGAIN if the modem has no room for them yet,
 * -ENODEV if it is not running or -EPERM if this modem may not transmit.
 */
int m17modem_send(const uint8_t *dibits, size_t nsym);

/**
 * Wait until every symbol queued has been transmitted.
 */
void m17modem_drain(void);

#ifdef __cplusplus
}
#endif

#endif /* M17MODEM_H */
