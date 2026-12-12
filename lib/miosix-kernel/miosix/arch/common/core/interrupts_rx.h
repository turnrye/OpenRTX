/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Miosix port to the Renesas RX610: unexpected interrupts.
 */

#ifndef INTERRUPTS_RX_H
#define INTERRUPTS_RX_H

/**
 * Called for an interrupt or exception nothing handles: reboots.
 */
void unexpectedInterrupt();

#endif //INTERRUPTS_RX_H
