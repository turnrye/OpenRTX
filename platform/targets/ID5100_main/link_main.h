/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef LINK_MAIN_H
#define LINK_MAIN_H

#include <pthread.h>

/**
 * Serve the head link on SCI1 forever: RTX_CONFIG into rtx_configure(),
 * RTX_STATUS at 10 Hz, TIME and STORE_STATE every second, SET_TIME into the
 * RTC, settings and codeplug from the EEPROM store, and the SCI5 debug
 * console between polls.
 *
 * @param rtxMutex: the rtx configuration mutex.
 */
void link_run(pthread_mutex_t *rtxMutex);

#endif /* LINK_MAIN_H */
