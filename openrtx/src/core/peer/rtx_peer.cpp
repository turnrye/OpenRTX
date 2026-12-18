/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/peer.h"
#include "core/state.h"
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
static uint8_t cfgMode; ///< Operating mode of the last configuration

void rtx_init(pthread_mutex_t *m)
{
    cfgMutex = m;
    memset(&status, 0, sizeof(status));
    status.opMode = OPMODE_NONE;
    status.opStatus = OFF;
    cfgMode = OPMODE_NONE;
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
    cfgMode = cfg->opMode;

    pthread_mutex_unlock(cfgMutex);
}

const rtxStatus_t *rtx_getStatus()
{
    status.opStatus = static_cast<uint8_t>(peer_value(PEER_OP_STATUS));
    status.lsfOk = (peer_value(PEER_LSF_OK) != 0);

    // The call the radio hears, if on the receiver this status stands for:
    // P25 and D-STAR have a header in place of M17's LSF
    struct callInfo call;
    peer_call(&call);
#ifdef CONFIG_DUAL_RX
    if (call.receiver != state.selected)
        call.mode = OPMODE_NONE;
#endif
    callInfo_toStatus(&call, &status);
    // A call is heard in the mode the radio runs, whatever the UI asked
    status.opMode = (call.mode != OPMODE_NONE) ? call.mode : cfgMode;
    if ((call.mode == OPMODE_P25) || (call.mode == OPMODE_DSTAR))
        status.lsfOk = call.active;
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

int rtx_addPacketRx(struct pktDesc *packet)
{
    (void)packet;
    return -ENOSYS;
}

int rtx_addPacketTx(struct pktDesc *packet)
{
    (void)packet;
    return -ENOSYS;
}
