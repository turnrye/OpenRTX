/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef REMOTEMODULATOR_H
#define REMOTEMODULATOR_H

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>
#include "protocols/M17/Datatypes.hpp"

namespace M17
{

/**
 * M17 modulator for a modem outside the MCU (interfaces/m17modem.h): frames
 * go to the modem as symbols, which it shapes and modulates. It stands in for
 * Modulator with the same interface, for the targets defining
 * CONFIG_M17_REMOTE_MODEM. Sending a frame waits while the modem has no room
 * for it, which paces the caller to the symbol rate as Modulator does.
 */
class RemoteModulator
{
public:
    /**
     * Constructor.
     */
    RemoteModulator();

    /**
     * Destructor.
     */
    ~RemoteModulator();

    /**
     * Initialise the modulator.
     */
    void init();

    /**
     * Shut the modulator down.
     */
    void terminate();

    /**
     * Start the modem for a transmission.
     *
     * @return true if the modem has been started.
     */
    bool start();

    /**
     * Send the 160 ms preamble Modulator sends: alternated +3 and -3 symbols.
     *
     * @return false if the transmission failed (see sendFrame()).
     */
    bool sendPreamble();

    /**
     * Send a frame. A frame the modem refuses, or has no room for within
     * SEND_TIMEOUT_MS, ends the transmission: this and every later frame
     * until the next start() are dropped.
     *
     * @param frame: M17 frame to be sent.
     * @return false if the transmission failed.
     */
    bool sendFrame(const frame_t &frame);

    /**
     * End the transmission: return when the modem has sent every symbol, at
     * once if the transmission failed.
     */
    void stop();

    /**
     * Invert the phase of the symbols sent.
     *
     * @param status: if set to true the phase is inverted.
     */
    void invertPhase(const bool status);

private:
    /// Frames of preamble, as Modulator::sendPreamble().
    static constexpr uint8_t PREAMBLE_FRAMES = 4;

    /// A frame of preamble: +3 -3 +3 -3 is 01 11 01 11.
    static constexpr uint8_t PREAMBLE_BYTE = 0x77;

    /// Flipping the first bit of each dibit inverts the phase of its symbol.
    static constexpr uint8_t INVERT_MASK = 0xAA;

    /// Wait between two tries when the modem has no room, in ms.
    static constexpr uint8_t RETRY_MS = 2;

    /// A frame the modem has had no room for during this time, in ms, five
    /// frames, ends the transmission.
    static constexpr uint16_t SEND_TIMEOUT_MS = 200;

    bool running;  ///< A transmission is under way.
    bool invPhase; ///< Invert the phase of the symbols.
};

} // namespace M17

#endif // REMOTEMODULATOR_H
