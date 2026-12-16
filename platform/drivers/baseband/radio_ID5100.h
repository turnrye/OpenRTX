/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RADIO_ID5100_H
#define RADIO_ID5100_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Give the rtx the receiver of the selected tuner: it squelches on RSSI and
 * gates the audio of that receiver from now on. The other receiver is the
 * caller's to set up.
 *
 * @param band: 0 for receiver A, 1 for B.
 */
void radioId5100_select(uint8_t band);

#ifdef __cplusplus
}
#endif

#endif // RADIO_ID5100_H
