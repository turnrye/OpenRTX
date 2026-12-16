/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/M17/RemoteModulator.hpp"
#include <cerrno>
#include "interfaces/delays.h"
#include "interfaces/m17modem.h"
#include "protocols/M17/Constants.hpp"

using namespace M17;

// Passed by reference to std::array::fill()
constexpr uint8_t RemoteModulator::PREAMBLE_BYTE;

RemoteModulator::RemoteModulator() : running(false), invPhase(false)
{
}

RemoteModulator::~RemoteModulator()
{
    terminate();
}

void RemoteModulator::init()
{
    running = false;
    invPhase = false;
}

void RemoteModulator::terminate()
{
    running = false;
}

bool RemoteModulator::start()
{
    if (running)
        return true;

    running = (m17modem_start() == 0);
    return running;
}

bool RemoteModulator::sendPreamble()
{
    frame_t preamble;
    preamble.fill(PREAMBLE_BYTE);

    for (uint8_t i = 0; i < PREAMBLE_FRAMES; i++) {
        if (!sendFrame(preamble))
            return false;
    }

    return true;
}

bool RemoteModulator::sendFrame(const frame_t &frame)
{
    if (running == false)
        return false;

    frame_t symbols = frame;
    if (invPhase) {
        for (auto &byte : symbols)
            byte ^= INVERT_MASK;
    }

    // A frame refused, or held back for five frames' time, ends the
    // transmission: the frames after it would go out with a hole before them
    // or none at all, while the transmitter stays keyed
    for (uint16_t waited = 0; waited < SEND_TIMEOUT_MS; waited += RETRY_MS) {
        int ret = m17modem_send(symbols.data(), FRAME_SYMBOLS);
        if (ret == 0)
            return true;
        if (ret != -EAGAIN)
            break;

        sleepFor(0, RETRY_MS);
    }

    running = false;
    return false;
}

void RemoteModulator::stop()
{
    if (running == false)
        return;

    m17modem_drain();
    running = false;
}

void RemoteModulator::invertPhase(const bool status)
{
    invPhase = status;
}
