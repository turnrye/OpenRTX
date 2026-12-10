/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Force-included into the codec2 sources on the radios: their fprintf calls,
 * error messages to stderr, have no console to reach.
 */

#ifndef NO_FPRINTF_H
#define NO_FPRINTF_H

#include <stdio.h>

#define fprintf(...) ((void)0)

#endif // NO_FPRINTF_H
