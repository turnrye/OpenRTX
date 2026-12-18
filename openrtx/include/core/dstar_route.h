/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DSTAR_ROUTE_H
#define DSTAR_ROUTE_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * D-STAR routing, as the radios with a DR mode build it: RPT1 is the
 * repeater reached, its callsign padded to seven characters and its module
 * letter eighth; RPT2 is the gateway of that repeater, the same callsign
 * with a G eighth. A radio working stations directly sends DIRECT in both.
 * Fields are eight characters and a NUL.
 */

/** Bytes of an RPT1, RPT2 or UR field, with the NUL. */
#define DSTAR_CALL_SIZE 9

/** What both repeater fields hold in direct mode. */
#define DSTAR_DIRECT "DIRECT"

/**
 * Tell whether a repeater field routes nowhere: DIRECT or empty.
 *
 * @param rpt: RPT1 or RPT2.
 * @return true in direct mode.
 */
bool dstarRoute_isDirect(const char *rpt);

/**
 * Write a repeater as RPT1 takes it: "W4BS B" or "w4bs   b" becomes
 * "W4BS   B", the callsign padded to seven characters and the module
 * eighth. A callsign without a module is left padded to seven.
 *
 * @param rpt: field rewritten in place, DSTAR_CALL_SIZE bytes.
 */
void dstarRoute_repeater(char *rpt);

/**
 * Write the gateway of a repeater: its callsign, padded to seven
 * characters, and a G.
 *
 * @param rpt1: repeater, as dstarRoute_repeater() writes it.
 * @param rpt2: gateway written, DSTAR_CALL_SIZE bytes.
 */
void dstarRoute_gateway(const char *rpt1, char *rpt2);

#ifdef __cplusplus
}
#endif

#endif /* DSTAR_ROUTE_H */
