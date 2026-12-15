/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PEER_STORAGE_H
#define PEER_STORAGE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * A UI's storage on the radio: nvmem.h and cps_io.h for a UI without its own.
 *
 * The UI's settings live in a 512-byte area on the radio, laid out as the
 * Linux emulator's state file: settings.c keeps two copies of the settings
 * there and vfo.c the VFO in checked slices, as on any radio. It is read
 * whole when first needed (two seconds at most: without the radio, defaults
 * are used) into a RAM copy that takes the writes; the peer thread writes
 * the changed blocks back. After a boot without the radio, nothing is
 * written back if the radio turns out to hold an area of its own.
 *
 * Codeplug records are read on demand through a small cache, emptied when
 * the radio reports a new codeplug generation.
 */

/**
 * Write the changed part of the settings area back. Called by the peer
 * thread.
 *
 * @param now: current time, in milliseconds.
 */
void peerStorage_task(long long now);

/**
 * Write the changed part of the settings area back and wait until the radio
 * took it: for the shutdown, once the settings are saved.
 *
 * @param timeout: longest wait, in milliseconds.
 * @return true if nothing is left to write.
 */
bool peerStorage_flush(unsigned timeout);

#ifdef __cplusplus
}
#endif

#endif // PEER_STORAGE_H
