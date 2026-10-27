/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef HWCONFIG_H
#define HWCONFIG_H

/*
 * The DMR debug tap test's radio: DMR and its tap enabled, the tap carried over
 * the USB virtual serial port so that both its output and its commands go
 * through functions the test fakes.
 */
#define CONFIG_DMR
#define CONFIG_DMR_DEBUG

#endif
