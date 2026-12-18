/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef REMOTEDEMODULATOR_H
#define REMOTEDEMODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>
#include <memory>
#include "interfaces/m17modem.h"
#include "protocols/M17/Datatypes.hpp"

namespace M17
{

/**
 * M17 demodulator for a modem outside the MCU (interfaces/m17modem.h): the
 * modem finds the syncwords and sends the soft symbols of each frame, this
 * class makes them into the soft bits FrameDecoder takes. It stands in for
 * Demodulator with the same interface, for the targets defining
 * CONFIG_M17_REMOTE_MODEM.
 *
 * A symbol gives its two coded bits as Demodulator::softSlice() would with
 * the outer level at M17_MODEM_SOFT_OUTER. The syncword bits come from the
 * syncword the modem found, with full confidence; a frame whose syncword was
 * missed takes the one of the latest stream or packet frame of its lock, or
 * before there is one the modem's guess.
 */
class RemoteDemodulator
{
public:
    /**
     * Constructor.
     */
    RemoteDemodulator();

    /**
     * Destructor.
     */
    ~RemoteDemodulator();

    /**
     * Allocate the frame buffer and initialise the demodulator.
     */
    void init();

    /**
     * Stop the modem and deallocate the frame buffer.
     */
    void terminate();

    /**
     * Start the modem and receive from now on: frames it held before are
     * dropped.
     */
    void startBasebandSampling();

    /**
     * Stop receiving; the lock, if any, is dropped.
     */
    void stopBasebandSampling();

    /**
     * Take the next frame from the modem. Waits POLL_MS when there is none,
     * as the analog demodulator waits for its samples.
     *
     * @param invertPhase: invert the phase of the received symbols.
     * @return true if a new frame is ready.
     */
    bool update(const bool invertPhase = false);

    /**
     * @return true while the modem is locked on an M17 transmission.
     */
    bool isLocked();

    /**
     * Get the soft bits of the latest frame, one per coded bit: 0x0000 is a
     * confident 0, 0xFFFF a confident 1.
     *
     * @return reference to the soft bits of the latest frame.
     */
    const softFrame_t &getSoftFrame();

private:
    /**
     * Make a received frame into soft bits and update the lock with it.
     *
     * @param frame: received frame.
     * @param invertPhase: invert the phase of its symbols.
     * @return true if it gave soft bits.
     */
    bool takeFrame(const struct m17ModemFrame &frame, const bool invertPhase);

    /**
     * The syncword to decode a frame with, when the modem missed its own.
     *
     * @param frame: received frame, M17_MODEM_SYNC_NONE.
     * @return M17_MODEM_SYNC_STREAM or M17_MODEM_SYNC_PACKET.
     */
    uint8_t missedSync(const struct m17ModemFrame &frame) const;

    /**
     * Fill the payload soft bits from the symbols of a frame.
     *
     * @param frame: received frame, with M17_MODEM_SYMBOLS symbols.
     * @param invertPhase: invert the phase of its symbols.
     */
    void sliceSymbols(const struct m17ModemFrame &frame,
                      const bool invertPhase);

    /**
     * Fill the syncword soft bits.
     *
     * @param sync: the syncword.
     */
    void setSyncword(const syncw_t &sync);

    /// Wait for a frame when none is there, in ms: an eighth of a frame.
    static constexpr uint8_t POLL_MS = 5;

    /// The lock ends after this time without frames, in ms: the modem says
    /// when it ends, this is for its message going lost on the link.
    static constexpr uint16_t LOCK_TIMEOUT_MS = 200;

    std::unique_ptr<softFrame_t> softFrame; ///< Soft bits of the latest frame.
    struct m17ModemFrame pending; ///< First frame of a lock, held for a turn.
    uint16_t idleMs;              ///< Time since the latest frame, in ms.
    uint8_t lastData;             ///< The lock's stream or packet syncword.
    bool locked;                  ///< The modem holds a lock.
    bool hasPending;              ///< pending holds a frame.
    bool receiving;               ///< Frames are taken from the modem.
};

} // namespace M17

#endif // REMOTEDEMODULATOR_H
