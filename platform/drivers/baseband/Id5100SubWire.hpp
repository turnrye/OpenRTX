/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 main unit: which SUB firmware answers, and the peer SUB's line
 * and thread on the RX610 (sub-cpu-study.md 6.4).
 */
#ifndef ID5100_SUBWIRE_HPP
#define ID5100_SUBWIRE_HPP

#include "Id5100SubPeer.hpp"
#include <cstdint>

namespace id5100
{

/** The SUB's firmware, as the probe finds it. */
enum class SubKind : uint8_t {
    Unknown = 0, ///< Not probed yet
    Stock = 1,   ///< Icom's: register frames (SubRegs, subSend())
    Peer = 2,    ///< OpenRTX's: core/peer on the SUB line
};

/**
 * Find which firmware the SUB runs, once it is out of reset: a peer SUB
 * holds SCRXD low with its hello queued; Icom's holds it high (its TXD is
 * only low for a requested reply). A SUB that answers nothing is left to
 * the stock path, whose frames then count as failed.
 *
 * @param windowMs: how long to watch SCRXD.
 * @return SubKind::Peer or SubKind::Stock.
 */
SubKind subProbe(unsigned windowMs);

/**
 * Start the peer SUB's line and its thread; once.
 *
 * @return the peer SUB.
 */
SubPeer &subPeerStart();

/**
 * Wait until the peer SUB reports the plan set last on its pins.
 *
 * @param ms: longest wait.
 * @return true if it did.
 */
bool subPeerWaitApplied(unsigned ms);

/**
 * @return the SUB line's bursts and the bursts the SUB did not take.
 */
unsigned subLineBursts();
unsigned subLineFailed();

} // namespace id5100

#endif // ID5100_SUBWIRE_HPP
