/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MODEM_SYMBOL_SINK_H
#define MODEM_SYMBOL_SINK_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "interfaces/symbolmodem.h"

namespace Modem
{

/**
 * The way out of a modulator whose physical layer is outside the MCU
 * (interfaces/symbolmodem.h): symbols in place of baseband. It packs the
 * symbols as the transport takes them and writes them a chunk at a time,
 * waiting while the transport has no room, which paces the modulator to
 * the symbol rate as BasebandOutput does.
 *
 * A write the transport refuses, or has no room for within SEND_TIMEOUT_MS,
 * ends the transmission: the symbols after it would go out after a hole, or
 * not at all while the transmitter stays keyed. Every symbol until the next
 * start() is dropped and error() tells why.
 */
class SymbolSink
{
public:
    /**
     * Constructor.
     *
     * @param ops: the transport, kept by reference.
     * @param priv: private pointer handed to the transport.
     * @param format: the symbol stream of the mode, as
     * Demodulator::streamFormat() gives it.
     */
    SymbolSink(const struct symbol_sink_ops &ops, void *priv,
               const struct symbolFormat &format);

    /**
     * Destructor.
     */
    ~SymbolSink();

    /**
     * Start a transmission.
     *
     * @return true if the transport runs.
     */
    bool start();

    /**
     * Queue a symbol. A chunk goes out, waiting for room, whenever one is
     * full.
     *
     * @param symbol: the symbol: -3, -1, +1 or +3, or -1 or +1.
     */
    void send(const int8_t symbol);

    /**
     * End the transmission: the symbols queued go out, and the call returns
     * once the transport has sent them, at once if the transmission failed.
     */
    void stop();

    /**
     * @return true between start() and stop(), while nothing failed.
     */
    bool running() const
    {
        return active;
    }

    /**
     * @return zero, or the error that ended the transmission: -ETIMEDOUT
     * when the transport had no room for too long, or the error the
     * transport returned.
     */
    int error() const
    {
        return lastError;
    }

private:
    /**
     * Write the symbols queued, waiting for room.
     */
    void flush();

    /**
     * End the transmission on an error.
     *
     * @param err: the error.
     */
    void fail(const int err);

    /// Largest chunk, in symbols: the DSP of the ID-5100 takes 255.
    static constexpr size_t MAX_CHUNK = 256;

    /// Longest wait for room in one write, in ms.
    static constexpr uint32_t RETRY_MS = 2;

    /// No room for this long, in ms, ends the transmission: five M17 frames.
    static constexpr uint32_t SEND_TIMEOUT_MS = 200;

    const struct symbol_sink_ops &ops;       ///< Transport
    void *priv;                              ///< Transport private data
    struct symbolFormat format;              ///< Symbol stream
    std::array<uint8_t, MAX_CHUNK / 4> bits; ///< Symbols queued, packed
    size_t chunk;                            ///< Symbols per write
    size_t pending;                          ///< Symbols queued
    int lastError;                           ///< Why the transmission ended
    bool active;                             ///< A transmission is going on
};

} // namespace Modem

#endif // MODEM_SYMBOL_SINK_H
