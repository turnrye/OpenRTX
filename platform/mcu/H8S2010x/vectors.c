/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The application's vector table, at the start of the app area: the boot
 * block reaches entry n through its trampolines (see startup.S).
 */
#include "h8s2010x.h"

#pragma GCC diagnostic ignored "-Woverride-init"

extern void h8s_reset(void);
extern void h8s_isrIrq1(void);
extern void h8s_isrSciRx(void);
extern void h8s_isrSciTx(void);
extern void h8s_isrTrc(void);
extern void h8s_isrDefault(void);

__attribute__((section(".vectors"),
               used)) void (*const h8s_vectors[VEC_COUNT])(void) = {
    [0 ... VEC_COUNT - 1] = h8s_isrDefault,
    [0] = h8s_reset,
    [VEC_IRQ1] = h8s_isrIrq1,
    [VEC_ERI3_2] = h8s_isrSciRx,
    [VEC_RXI3_2] = h8s_isrSciRx,
    [VEC_TXI3_2] = h8s_isrSciTx,
    [VEC_TRC] = h8s_isrTrc,
};
