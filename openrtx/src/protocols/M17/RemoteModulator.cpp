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

void RemoteModulator::sendPreamble()
{
    frame_t preamble;
    preamble.fill(PREAMBLE_BYTE);

    for (uint8_t i = 0; i < PREAMBLE_FRAMES; i++)
        sendFrame(preamble);
}

void RemoteModulator::sendFrame(const frame_t &frame)
{
    frame_t symbols = frame;
    if (invPhase) {
        for (auto &byte : symbols)
            byte ^= INVERT_MASK;
    }

    for (uint16_t waited = 0; waited < SEND_TIMEOUT_MS; waited += RETRY_MS) {
        if (m17modem_send(symbols.data(), FRAME_SYMBOLS) != -EAGAIN)
            return;

        sleepFor(0, RETRY_MS);
    }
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
