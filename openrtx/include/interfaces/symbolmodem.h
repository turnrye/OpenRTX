/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SYMBOLMODEM_H
#define SYMBOLMODEM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A physical layer outside the MCU, at the symbol level: a coprocessor (a
 * DSP, a modem chip) filters, times and detects the symbols, the modem
 * engine of protocols/modem runs the rest on the MCU: syncword search, the
 * lock, slicing and framing through the mode's own hooks. Any mode the
 * engine runs can use it, whatever its frames look like.
 *
 * A transport implements struct symbol_source_ops to receive and struct
 * symbol_sink_ops to transmit, with a private pointer of its own, so that a
 * radio with two receivers can run two of them.
 */

/**
 * Bit of softSymbol.flags: the stream broke before this symbol, a lock held
 * on what came before must not go on into it.
 */
#define SYMBOL_BREAK 0x01

/**
 * Bit of softSymbol.flags: no symbol, only the flags.
 */
#define SYMBOL_EMPTY 0x02

/**
 * Reliability of a symbol the source is sure of.
 */
#define SYMBOL_RELIABLE 255

/**
 * A received symbol.
 */
struct softSymbol {
    int16_t value;       ///< Soft value at the symbol centre
    uint8_t reliability; ///< 0 erased to SYMBOL_RELIABLE sure
    uint8_t flags;       ///< SYMBOL_BREAK, SYMBOL_EMPTY
};

/**
 * Pulse shape of a symbol stream, as Modem::Pulse.
 */
enum symbolPulse {
    SYMBOL_PULSE_RRC = 0,           ///< Root raised cosine
    SYMBOL_PULSE_RAISED_COSINE = 1, ///< Raised cosine
    SYMBOL_PULSE_GAUSSIAN = 2,      ///< Gaussian
};

/**
 * The symbol stream of a mode. The engine fills the first fields from the
 * mode's profile, enough for a transport to pick its physical layer; the
 * transport fills the last ones when it starts.
 */
struct symbolFormat {
    uint32_t symbolRate;   ///< Symbols per second
    uint32_t deviation;    ///< Outer symbol deviation, in Hz
    uint16_t frameSymbols; ///< Frame length, 0 when it varies
    uint8_t levels;        ///< Symbol levels: 2 or 4
    uint8_t pulse;         ///< enum symbolPulse

    int16_t outer;         ///< Source: soft value of an outer symbol
    uint16_t idleMs;       ///< Source: lock held this long without symbols
    uint16_t chunk;        ///< Sink: symbols per write, at most
    bool trackLevels;      ///< Source: the levels drift, estimate them
};

/**
 * Received symbols from a transport. The functions are called from the
 * thread running the demodulator.
 */
struct symbol_source_ops {
    /**
     * Start receiving the stream of a mode. Symbols the transport held
     * before are dropped.
     *
     * @param priv: transport private data.
     * @param format: the stream, its last fields to be filled.
     * @return zero on success, -ENODEV if there is no transport, -ENOTSUP
     * if it cannot receive the stream or another negative error code.
     */
    int (*start)(void *priv, struct symbolFormat *format);

    /**
     * Stop receiving.
     *
     * @param priv: transport private data.
     */
    void (*stop)(void *priv);

    /**
     * Take the oldest symbols received, waiting for some at most waitMs.
     *
     * @param priv: transport private data.
     * @param symbols: where the symbols go.
     * @param max: room in symbols.
     * @param waitMs: longest wait for a symbol, in ms.
     * @return the number of symbols taken, zero if none came, or a negative
     * error code: -ENODEV if the transport is not running.
     */
    int (*read)(void *priv, struct softSymbol *symbols, size_t max,
                uint32_t waitMs);
};

/**
 * Symbols to transmit through a transport, which shapes and modulates them.
 * The functions are called from the thread running the modulator.
 */
struct symbol_sink_ops {
    /**
     * Start a transmission of the stream of a mode.
     *
     * @param priv: transport private data.
     * @param format: the stream, its chunk to be filled.
     * @return zero on success, -ENODEV if there is no transport, -ENOTSUP
     * if it cannot send the stream, -EPERM if it may not transmit or another
     * negative error code.
     */
    int (*start)(void *priv, struct symbolFormat *format);

    /**
     * Queue symbols, waiting for room at most waitMs.
     *
     * @param priv: transport private data.
     * @param bits: the symbols' bits, packed as in a frame of the engine:
     * two bits a symbol for four levels (01 +3, 00 +1, 10 -1, 11 -3), one
     * for two (1 the negative level), most significant first.
     * @param count: symbols, at most format->chunk.
     * @param waitMs: longest wait for room, in ms.
     * @return zero when queued, -EAGAIN if there was no room, -ENODEV if the
     * transport is not running, -EPERM if it may not transmit or another
     * negative error code.
     */
    int (*write)(void *priv, const uint8_t *bits, size_t count,
                 uint32_t waitMs);

    /**
     * Return when every symbol queued has been transmitted.
     *
     * @param priv: transport private data.
     */
    void (*drain)(void *priv);

    /**
     * End the transmission.
     *
     * @param priv: transport private data.
     */
    void (*stop)(void *priv);

    /**
     * Queue symbols of unmodulated carrier, in line with the symbols: the
     * slots of a TDMA mode that are not its own. Optional: NULL when the
     * transport cannot send carrier, which a TDMA mode then cannot send on.
     *
     * @param priv: transport private data.
     * @param count: symbols, at most format->chunk.
     * @param waitMs: longest wait for room, in ms.
     * @return as write().
     */
    int (*carrier)(void *priv, size_t count, uint32_t waitMs);

    /**
     * Have the transport time a TDMA mode's bursts itself, from now to
     * stop(): each burst() goes at the next slot of its schedule, carrier
     * between, the PA keyed around each burst (and off until the first).
     * Optional: NULL when the transport cannot, the mode then writes its
     * own carrier and cannot follow a repeater.
     *
     * @param priv: transport private data.
     * @param timeslot: 0 on the transport's own timing (direct mode); 1 or
     * 2 on that timeslot of the repeater the transport's source receives.
     * @return zero on success, -ENOTSUP if the transport cannot (an older
     * coprocessor) or another negative error code.
     */
    int (*slotTiming)(void *priv, uint8_t timeslot);

    /**
     * Queue a burst at the next slot, after slotTiming(): its symbols, as
     * write() takes them.
     *
     * @param priv: transport private data.
     * @param bits: the symbols' bits.
     * @param count: symbols, at most format->chunk.
     * @param waitMs: longest wait for room, in ms.
     * @return as write().
     */
    int (*burst)(void *priv, const uint8_t *bits, size_t count,
                 uint32_t waitMs);
};

/**
 * A radio's symbol modem: the transport its modes of the modem engine take
 * their symbols from, and send theirs to, in place of the baseband.
 */
struct symbolModem {
    const struct symbol_source_ops *source; ///< Received symbols
    void *sourcePriv;                       ///< Private data of source
    const struct symbol_sink_ops *sink;     ///< Symbols to transmit
    void *sinkPriv;                         ///< Private data of sink
};

/**
 * Get the radio's symbol modem. Provided by the targets defining
 * CONFIG_SYMBOL_MODEM, whose modes of the modem engine then run on it.
 *
 * @return the symbol modem, or NULL to run the modes on the baseband.
 */
const struct symbolModem *symbolModem_get(void);

#ifdef __cplusplus
}
#endif

#endif // SYMBOLMODEM_H
