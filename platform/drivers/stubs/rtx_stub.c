/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <string.h>
#include "interfaces/delays.h"
#include "rtx/rtx.h"

/*
 * Stand-in for the rtx stage on targets whose radio is not driven by the
 * local CPU, such as a control head waiting for its link to the radio unit.
 * It keeps the last configuration so the UI reads back what it set, and
 * reports the radio as idle.
 */

static pthread_mutex_t *cfgMutex;
static rtxStatus_t rtxStatus;

void rtx_init(pthread_mutex_t *m)
{
    cfgMutex = m;
    memset(&rtxStatus, 0x00, sizeof(rtxStatus));
    rtxStatus.opStatus = OFF;
}

void rtx_terminate()
{
    rtxStatus.opStatus = OFF;
}

void rtx_configure(const rtxStatus_t *cfg)
{
    if (cfgMutex != NULL)
        pthread_mutex_lock(cfgMutex);

    memcpy(&rtxStatus, cfg, sizeof(rtxStatus));
    rtxStatus.opStatus = OFF;

    if (cfgMutex != NULL)
        pthread_mutex_unlock(cfgMutex);
}

const rtxStatus_t *rtx_getStatus()
{
    return &rtxStatus;
}

void rtx_task()
{
    /* The rtx thread runs at high priority: do not starve the others */
    sleepFor(0u, 30u);
}

rssi_t rtx_getRssi()
{
    return -121; // S1 level: -121dBm
}

bool rtx_rxSquelchOpen()
{
    return false;
}

uint32_t rtx_modes()
{
    return 1u << OPMODE_FM;
}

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
