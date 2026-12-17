/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef M17_FRAME_SYMBOL_SOURCE_H
#define M17_FRAME_SYMBOL_SOURCE_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <array>
#include <cstddef>
#include <cstdint>
#include "interfaces/m17modem.h"
#include "interfaces/symbolmodem.h"
#include "protocols/M17/Constants.hpp"
#include "protocols/M17/Datatypes.hpp"

namespace M17
{

/**
 * A symbol source (interfaces/symbolmodem.h) over an M17 modem that frames
 * what it receives itself (interfaces/m17modem.h): each frame becomes its
 * syncword and its payload again, so that the modem engine receives it as
 * it would a local baseband, and the M17 demodulator slices, checks and
 * delivers it with its own hooks. Give OPS and the source to
 * Demodulator::setSymbolSource().
 *
 * The modem sends the syncword it found rather than its symbols, so the
 * syncword goes out as outer and inner symbols at the modem's level:
 * - one the modem missed, where its lock held, is the lock's latest stream
 *   or packet syncword, or before there is one the modem's guess, at half
 *   reliability;
 * - an end of transmission is the EOT syncword and an erased payload, which
 *   the demodulator delivers and then drops the lock on;
 * - a lost lock is an empty symbol that breaks the stream;
 * - a new lock breaks the stream at its syncword.
 *
 * The payload symbols take their reliability from the frame's quality.
 * The modem's levels are fixed: the engine does not estimate them.
 */
class FrameSymbolSource
{
public:
    /**
     * Constructor.
     *
     * @param ops: the modem, kept by reference.
     * @param priv: private pointer handed to the modem.
     */
    FrameSymbolSource(const struct m17modem_ops &ops, void *priv);

    /**
     * Destructor.
     */
    ~FrameSymbolSource();

    /// The source, for Demodulator::setSymbolSource() with this object.
    static const struct symbol_source_ops OPS;

    /// The lock ends after this time without frames, in ms: the modem says
    /// when it ends, this is for its message going lost on the link.
    static constexpr uint16_t LOCK_TIMEOUT_MS = 200;

private:
    /**
     * symbol_source_ops::start: start the modem, for M17 only.
     */
    static int start(void *priv, struct symbolFormat *format);

    /**
     * symbol_source_ops::stop: stop the modem.
     */
    static void stop(void *priv);

    /**
     * symbol_source_ops::read: the symbols of the frames received.
     */
    static int read(void *priv, struct softSymbol *symbols, size_t max,
                    uint32_t waitMs);

    /**
     * Make a received frame into symbols.
     *
     * @param frame: received frame.
     */
    void expand(const struct m17ModemFrame &frame);

    /**
     * The syncword to decode a frame with, when the modem missed its own.
     *
     * @param frame: received frame, M17_MODEM_SYNC_NONE.
     * @return M17_MODEM_SYNC_STREAM or M17_MODEM_SYNC_PACKET.
     */
    uint8_t missedSync(const struct m17ModemFrame &frame) const;

    /**
     * Queue the symbols of a syncword.
     *
     * @param sync: the syncword.
     * @param reliability: reliability of its symbols.
     */
    void pushSyncword(const syncw_t &sync, const uint8_t reliability);

    /**
     * Queue a symbol.
     *
     * @param value: its soft value.
     * @param reliability: its reliability.
     * @param flags: its flags, SYMBOL_BREAK and SYMBOL_EMPTY.
     */
    void push(const int16_t value, const uint8_t reliability,
              const uint8_t flags);

    const struct m17modem_ops &ops;                     ///< The modem
    void *priv;                                         ///< Its private data
    std::array<struct softSymbol, FRAME_SYMBOLS> queue; ///< Symbols to read
    size_t head;                                        ///< Next symbol to read
    size_t count;                                       ///< Symbols queued
    uint8_t lastData;     ///< The lock's stream or packet syncword
    uint8_t pendingFlags; ///< Flags of the next symbol queued
};

} // namespace M17

#endif // M17_FRAME_SYMBOL_SOURCE_H
