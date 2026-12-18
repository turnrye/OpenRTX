/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Force-included into the vocoder sources on the radios: their printf calls,
 * the error messages of div_s() before abort(), have no console to reach.
 */

#ifndef NO_PRINTF_H
#define NO_PRINTF_H

#include <cstdio>

#define printf(...) ((void)0)

#endif // NO_PRINTF_H
