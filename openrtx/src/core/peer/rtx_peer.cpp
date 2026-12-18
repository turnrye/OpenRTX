/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/peer.h"
#include "interfaces/delays.h"
#include "rtx/rtx.h"
#include <cerrno>
#include <cstring>

/*
 * The rtx stage of a UI: the radio is on another processor and configures
 * itself from the state it masters, so the configuration the UI posts is
 * only kept to be read back. What the rtx reports comes from the radio's
 * values. The rtx thread runs core/peer.
 */

/// How often the rtx thread runs core/peer
static constexpr unsigned PEER_TICK_MS = 5;
/// RSSI shown without a radio: S0
static constexpr rssi_t NO_RSSI = -127;

static pthread_mutex_t *cfgMutex;
static rtxStatus_t status;

void rtx_init(pthread_mutex_t *m)
{
    cfgMutex = m;
    memset(&status, 0, sizeof(status));
    status.opMode = OPMODE_NONE;
    status.opStatus = OFF;
}

void rtx_terminate()
{
    status.opStatus = OFF;
}

void rtx_configure(const rtxStatus_t *cfg)
{
    pthread_mutex_lock(cfgMutex);

    // The configuration is everything before lsfOk
    uint8_t opStatus = status.opStatus;
    memcpy(&status, cfg, offsetof(rtxStatus_t, lsfOk));
    status.opStatus = opStatus;

    pthread_mutex_unlock(cfgMutex);
}

const rtxStatus_t *rtx_getStatus()
{
    status.opStatus = static_cast<uint8_t>(peer_value(PEER_OP_STATUS));
    status.lsfOk = (peer_value(PEER_LSF_OK) != 0);

    // The call information the radio's operating mode keeps there
    struct peerCall call;
    if (peer_getCall(&call)) {
        peer_callToStatus(&call, &status);

        // A P25 or D-STAR call being received has its header, in place of
        // M17's LSF
        if (((call.mode == OPMODE_P25) || (call.mode == OPMODE_DSTAR))
            && ((call.flags & PEER_CALL_ACTIVE) != 0))
            status.lsfOk = true;
    }
#ifdef CONFIG_M17_REFLECTOR
    status.reflLink = static_cast<uint8_t>(peer_value(PEER_REFL_STATE));
#endif

    return &status;
}

void rtx_task()
{
    peer_task();
    sleepFor(0u, PEER_TICK_MS);
}

rssi_t rtx_getRssi()
{
    if (!peer_linkUp())
        return NO_RSSI;

    return static_cast<rssi_t>(peer_value(PEER_RSSI));
}

bool rtx_rxSquelchOpen()
{
    return peer_value(PEER_SQUELCH) != 0;
}

uint32_t rtx_modes()
{
    // FM until the radio told its own
    const uint32_t modes = static_cast<uint32_t>(peer_value(PEER_MODES));
    return (modes != 0) ? modes : (1u << OPMODE_FM);
}

#ifdef CONFIG_DUAL_RX
rssi_t rtx_getRssiAlt()
{
    if (!peer_linkUp())
        return NO_RSSI;

    return static_cast<rssi_t>(peer_value(PEER_RSSI_B));
}

bool rtx_rxSquelchOpenAlt()
{
    return peer_value(PEER_SQUELCH_B) != 0;
}
#endif

// A packet mode's frames cross to the radio's rtx stage (core/peer's packet
// port)
int rtx_addPacketRx(struct pktDesc *packet)
{
    return peer_packetRx(packet);
}

int rtx_addPacketTx(struct pktDesc *packet)
{
    return peer_packetTx(packet);
}
