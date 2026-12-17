/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/M17/RemoteDemodulator.hpp"
#include <algorithm>
#include <cstdlib>
#include "interfaces/delays.h"
#include "protocols/M17/Constants.hpp"
#include "protocols/M17/Utils.hpp"

using namespace M17;

/// Soft bits of the syncword at the start of a frame.
static constexpr size_t SYNC_BITS = 2 * SYNCWORD_SYMBOLS;

/// Soft value of a bit with no confidence either way.
static constexpr uint16_t SOFT_UNSURE = UINT16_MAX / 2;

/// Outer symbol level, and the threshold between an inner and an outer
/// symbol, as Demodulator::hardSlice() sets it.
static constexpr int32_t OUTER = M17_MODEM_SOFT_OUTER;
static constexpr int32_t OUTER_THRESHOLD = (2 * OUTER) / 3;

RemoteDemodulator::RemoteDemodulator() :
    idleMs(0), lastData(M17_MODEM_SYNC_NONE), locked(false), hasPending(false),
    receiving(false)
{
}

RemoteDemodulator::~RemoteDemodulator()
{
    terminate();
}

void RemoteDemodulator::init()
{
    softFrame = std::make_unique<softFrame_t>();
    idleMs = 0;
    lastData = M17_MODEM_SYNC_NONE;
    locked = false;
    hasPending = false;
    receiving = false;
}

void RemoteDemodulator::terminate()
{
    stopBasebandSampling();
    m17modem_stop();
    softFrame.reset();
}

void RemoteDemodulator::startBasebandSampling()
{
    struct m17ModemFrame stale;

    m17modem_start();
    while (m17modem_receive(&stale) == 0)
        ;

    idleMs = 0;
    receiving = true;
}

void RemoteDemodulator::stopBasebandSampling()
{
    receiving = false;
    locked = false;
    hasPending = false;
}

bool RemoteDemodulator::update(const bool invertPhase)
{
    struct m17ModemFrame frame;

    if (hasPending) {
        hasPending = false;
        return takeFrame(pending, invertPhase);
    }

    if ((receiving == false) || (m17modem_receive(&frame) != 0)) {
        sleepFor(0, POLL_MS);
        idleMs += POLL_MS;
        if (idleMs >= LOCK_TIMEOUT_MS)
            locked = false;

        return false;
    }

    idleMs = 0;

    // A new lock while one holds: report the old one lost for a turn, so the
    // application starts the frame decoder over
    if (frame.newLock && locked) {
        pending = frame;
        hasPending = true;
        locked = false;
        return false;
    }

    return takeFrame(frame, invertPhase);
}

bool RemoteDemodulator::isLocked()
{
    return locked;
}

const softFrame_t &RemoteDemodulator::getSoftFrame()
{
    return *softFrame;
}

bool RemoteDemodulator::takeFrame(const struct m17ModemFrame &frame,
                                  const bool invertPhase)
{
    // A new lock has not shown yet whether it carries a stream or packets
    if (frame.newLock)
        lastData = M17_MODEM_SYNC_NONE;

    uint8_t sync = frame.sync;
    switch (sync) {
        case M17_MODEM_SYNC_LOST:
            locked = false;
            return false;

        case M17_MODEM_SYNC_EOT:
            // As the analog demodulator, hand out the EOT frame as the lock
            // ends: its payload carries nothing
            setSyncword(EOT_SYNC_WORD);
            std::fill(softFrame->begin() + SYNC_BITS, softFrame->end(),
                      SOFT_UNSURE);
            locked = false;
            return true;

        case M17_MODEM_SYNC_NONE:
            sync = missedSync(frame);
            break;

        case M17_MODEM_SYNC_STREAM:
        case M17_MODEM_SYNC_PACKET:
            lastData = sync;
            break;

        case M17_MODEM_SYNC_LSF:
        case M17_MODEM_SYNC_BERT:
            break;

        default:
            return false;
    }

    if (frame.nsym != M17_MODEM_SYMBOLS)
        return false;

    static const syncw_t *const syncwords[] = {
        nullptr,           &LSF_SYNC_WORD,  &STREAM_SYNC_WORD,
        &PACKET_SYNC_WORD, &BERT_SYNC_WORD,
    };
    setSyncword(*syncwords[sync]);
    sliceSymbols(frame, invertPhase);
    locked = true;
    return true;
}

uint8_t RemoteDemodulator::missedSync(const struct m17ModemFrame &frame) const
{
    // The lock's own data syncword, once it showed one; the modem's guess
    // before that (right after the LSF); a stream, the common case, when the
    // modem has none
    if (lastData != M17_MODEM_SYNC_NONE)
        return lastData;
    if (frame.guess != M17_MODEM_SYNC_NONE)
        return frame.guess;

    return M17_MODEM_SYNC_STREAM;
}

void RemoteDemodulator::sliceSymbols(const struct m17ModemFrame &frame,
                                     const bool invertPhase)
{
    for (size_t i = 0; i < M17_MODEM_SYMBOLS; i++) {
        int32_t sym = frame.symbols[i];
        if (invertPhase)
            sym = -sym;

        // Demodulator::softSlice(): the sign bit decided at zero, the outer
        // bit at the inner/outer threshold on the symbol's side, each fully
        // confident a third of the outer level from its boundary
        bool negative = (sym <= 0);
        bool outerSym = (sym > OUTER_THRESHOLD) || (sym < -OUTER_THRESHOLD);
        int32_t threshold = negative ? -OUTER_THRESHOLD : OUTER_THRESHOLD;
        uint32_t signDist = 3 * std::abs(sym);
        uint32_t outerDist = 3 * std::abs(sym - threshold);

        (*softFrame)[SYNC_BITS + 2 * i] = softBit(negative, signDist, OUTER);
        (*softFrame)[SYNC_BITS + 2 * i + 1] = softBit(outerSym, outerDist,
                                                      OUTER);
    }
}

void RemoteDemodulator::setSyncword(const syncw_t &sync)
{
    for (size_t i = 0; i < SYNC_BITS; i++)
        (*softFrame)[i] = getBit(sync, i) ? UINT16_MAX : 0;
}
