/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Miosix port to the Renesas RX610 (RXv1), big-endian data.
 */

#ifndef ARCH_SETTINGS_H
#define ARCH_SETTINGS_H

namespace miosix {

/// \internal Registers saved at a context switch (21*4=84 bytes):
/// [0] USP, [1..15] R1..R15, [16] PC, [17] PSW, [18] FPSW, [19] ACC high,
/// [20] ACC middle. R0 is the interrupt stack pointer during the switch.
/// As on ARM7, the whole context goes to ctxsave, nothing to the stack:
/// the RX pushes PC/PSW on the interrupt stack (ISP), not on the thread's.
const unsigned int CTXSAVE_SIZE=21;

/// \internal Nothing is saved on the thread stack.
const unsigned int CTXSAVE_ON_STACK=0;

/// \internal RX ABI stack alignment.
const unsigned int CTXSAVE_STACK_ALIGNMENT=4;

} //namespace miosix

#endif //ARCH_SETTINGS_H
