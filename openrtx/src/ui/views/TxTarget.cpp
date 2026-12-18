/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "views/TxTarget.hpp"
#include "base/UiFormat.hpp"
#include "core/state.h"
#include "views/UiMemory.hpp"

#include <cctype>
#include <cstring>

namespace ortxui
{

/**
 * Copy a callsign, upper case, into a field.
 *
 * @param dst: field.
 * @param size: its size, with the NUL.
 * @param src: callsign.
 */
static void copyCall(char *dst, size_t size, const char *src)
{
    size_t n = 0;
    for (; (n + 1 < size) && (src[n] != '\0'); n++)
        dst[n] = static_cast<char>(toupper(static_cast<unsigned char>(src[n])));
    memset(&dst[n], 0, size - n);
}

bool setTxTarget(const TxTarget &t)
{
    struct settings &st = state.settings;
    const bool text = (t.call != nullptr) && (t.call[0] != '\0');

    if (!modeAvailable(t.mode))
        return false;

    switch (t.mode) {
        case OPMODE_M17:
            if (!text)
                return false;
            copyCall(state.channel.m17_dest, sizeof(state.channel.m17_dest),
                     t.call);
            break;
        case OPMODE_DMR:
            if ((t.id == 0) || (t.id > ID_MAX))
                return false;
            st.dmr_talkgroup = t.id;
            st.dmr_private_call = t.group ? 0 : 1;
            break;
        case OPMODE_P25:
            /* P25 calls a unit in a private call session, not here. */
            if (!t.group || (t.id == 0) || (t.id > P25_TALKGROUP_MAX))
                return false;
            st.p25_dstId = t.id;
            break;
        case OPMODE_DSTAR:
            if (!text)
                return false;
            copyCall(st.dstar_ur, sizeof(st.dstar_ur), t.call);
            break;
        default:
            return false;
    }

    state.channel.mode = t.mode;
    return true;
}

bool txDirect()
{
    return state.channel.tx_frequency == state.channel.rx_frequency;
}

bool setTxDirect(bool direct)
{
    channel_t &ch = state.channel;
    const int32_t shift = static_cast<int32_t>(ch.tx_frequency)
                        - static_cast<int32_t>(ch.rx_frequency);

    if (direct) {
        if (shift != 0)
            uiMemory.repeaterShift = shift;
        ch.tx_frequency = ch.rx_frequency;
        return true;
    }

    if (shift != 0)
        return true;
    if (uiMemory.repeaterShift == 0)
        return false;

    ch.tx_frequency = static_cast<freq_t>(static_cast<int32_t>(ch.rx_frequency)
                                          + uiMemory.repeaterShift);
    return true;
}

} // namespace ortxui
