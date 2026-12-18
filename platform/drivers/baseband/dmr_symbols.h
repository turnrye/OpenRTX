/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DMR_SYMBOLS_H
#define DMR_SYMBOLS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * How long a repeater's downlink stays known after its last sync, for a
 * transmission to start on its timing without a wake-up: 1 s at least (the
 * default). A bench test whose downlink stops before the uplink is keyed
 * holds it longer; the symbol modem must then hold its slot timing as long
 * (dspHost_setDmrTxTiming()'s hold on the ID-5100).
 *
 * @param ms: the hold, ms.
 */
void dmrSymbols_setDownlinkHold(uint32_t ms);

#ifdef __cplusplus
}
#endif

#endif /* DMR_SYMBOLS_H */
