/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Miosix port to the Renesas RX610: unexpected interrupts.
 */

#include "kernel/logging.h"
#include "interfaces/portability.h"
#include "interrupts.h"

void unexpectedInterrupt()
{
    IRQerrorLog("\r\n***Unexpected interrupt\r\n");
    miosix_private::IRQsystemReboot();
}
