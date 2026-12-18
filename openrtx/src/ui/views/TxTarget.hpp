/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_TXTARGET_HPP
#define ORTX_UI_TXTARGET_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>

namespace ortxui
{

/**
 * Whom the radio calls on its next transmission: a talkgroup or a station,
 * in the format of its mode.
 */
struct TxTarget {
    const char *call; ///< M17 destination or D-STAR UR, a callsign
    uint32_t id;      ///< DMR or P25 talkgroup or ID
    uint8_t mode;     ///< Operating mode
    bool group;       ///< A talkgroup, not one station
};

/**
 * Call a target: switch the selected tuner to its mode and make it the
 * destination of the next transmission, the M17 destination, the DMR
 * talkgroup or private call, the P25 talkgroup or the D-STAR UR. The caller
 * asks the rtx to follow.
 *
 * @param t: target.
 * @return false if the radio does not run the mode, or the mode cannot
 * call such a target (a P25 unit, a callsign without text).
 */
bool setTxTarget(const TxTarget &t);

/**
 * Tell whether the selected tuner works directly, transmitting on its
 * receive frequency, rather than through a repeater.
 *
 * @return true on a simplex channel.
 */
bool txDirect();

/**
 * Work directly (talkaround), transmitting on the receive frequency, or
 * through the repeater again, on the input it had. The caller asks the rtx
 * to follow.
 *
 * @param direct: true for direct.
 * @return false if there is no repeater input to go back to.
 */
bool setTxDirect(bool direct);

} // namespace ortxui

#endif /* ORTX_UI_TXTARGET_HPP */
