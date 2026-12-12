/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Miosix port to the Renesas RX610 (RXv1), big-endian data.
 */

#ifndef PORTABILITY_IMPL_H
#define PORTABILITY_IMPL_H

#include "config/miosix_settings.h"

/**
 * \addtogroup Drivers
 * \{
 */

extern "C" {
extern volatile unsigned int *ctxsave;
}

/**
 * \internal
 * Save the interrupted thread into ctxsave. Use as the first statement of a
 * naked interrupt handler. On entry the CPU runs on ISP with I=0, and the
 * interrupted PC and PSW are at [R0] and 4[R0] (pushed by the hardware).
 * Layout: [0] USP, [1..15] R1..R15, [16] PC, [17] PSW, [18] FPSW,
 * [19] ACC bits 63:32, [20] ACC bits 47:16 (as the FreeRTOS RX ports).
 */
#define saveContext()                                                        \
{                                                                            \
    asm volatile("push.l  r15                \n\t"                           \
                 "mov.l   #_ctxsave, r15     \n\t"                           \
                 "mov.l   [r15], r15         \n\t"                           \
                 "mov.l   r1, 4[r15]         \n\t"                           \
                 "mov.l   r2, 8[r15]         \n\t"                           \
                 "mov.l   r3, 12[r15]        \n\t"                           \
                 "mov.l   r4, 16[r15]        \n\t"                           \
                 "mov.l   r5, 20[r15]        \n\t"                           \
                 "mov.l   r6, 24[r15]        \n\t"                           \
                 "mov.l   r7, 28[r15]        \n\t"                           \
                 "mov.l   r8, 32[r15]        \n\t"                           \
                 "mov.l   r9, 36[r15]        \n\t"                           \
                 "mov.l   r10, 40[r15]       \n\t"                           \
                 "mov.l   r11, 44[r15]       \n\t"                           \
                 "mov.l   r12, 48[r15]       \n\t"                           \
                 "mov.l   r13, 52[r15]       \n\t"                           \
                 "mov.l   r14, 56[r15]       \n\t"                           \
                 "pop     r14                \n\t" /* thread's r15 */        \
                 "mov.l   r14, 60[r15]       \n\t"                           \
                 "mvfc    usp, r14           \n\t"                           \
                 "mov.l   r14, [r15]         \n\t"                           \
                 "mov.l   [r0], r14          \n\t" /* PC */                  \
                 "mov.l   r14, 64[r15]       \n\t"                           \
                 "mov.l   4[r0], r14         \n\t" /* PSW */                 \
                 "mov.l   r14, 68[r15]       \n\t"                           \
                 "mvfc    fpsw, r14          \n\t"                           \
                 "mov.l   r14, 72[r15]       \n\t"                           \
                 "mvfachi r14                \n\t"                           \
                 "mov.l   r14, 76[r15]       \n\t"                           \
                 "mvfacmi r14                \n\t"                           \
                 "mov.l   r14, 80[r15]       \n\t");                         \
}

/**
 * \internal
 * Resume the thread ctxsave points to (possibly another one): reload its
 * registers, patch its PC/PSW into the hardware frame on ISP, then RTE.
 */
#define restoreContext()                                                     \
{                                                                            \
    asm volatile("mov.l   #_ctxsave, r15     \n\t"                           \
                 "mov.l   [r15], r15         \n\t"                           \
                 "mov.l   80[r15], r14       \n\t"                           \
                 "shll    #16, r14           \n\t"                           \
                 "mvtaclo r14                \n\t"                           \
                 "mov.l   76[r15], r14       \n\t"                           \
                 "mvtachi r14                \n\t"                           \
                 "mov.l   72[r15], r14       \n\t"                           \
                 "mvtc    r14, fpsw          \n\t"                           \
                 "mov.l   64[r15], r14       \n\t"                           \
                 "mov.l   r14, [r0]          \n\t"                           \
                 "mov.l   68[r15], r14       \n\t"                           \
                 "mov.l   r14, 4[r0]         \n\t"                           \
                 "mov.l   [r15], r14         \n\t"                           \
                 "mvtc    r14, usp           \n\t"                           \
                 "mov.l   4[r15], r1         \n\t"                           \
                 "mov.l   8[r15], r2         \n\t"                           \
                 "mov.l   12[r15], r3        \n\t"                           \
                 "mov.l   16[r15], r4        \n\t"                           \
                 "mov.l   20[r15], r5        \n\t"                           \
                 "mov.l   24[r15], r6        \n\t"                           \
                 "mov.l   28[r15], r7        \n\t"                           \
                 "mov.l   32[r15], r8        \n\t"                           \
                 "mov.l   36[r15], r9        \n\t"                           \
                 "mov.l   40[r15], r10       \n\t"                           \
                 "mov.l   44[r15], r11       \n\t"                           \
                 "mov.l   48[r15], r12       \n\t"                           \
                 "mov.l   52[r15], r13       \n\t"                           \
                 "mov.l   56[r15], r14       \n\t"                           \
                 "mov.l   60[r15], r15       \n\t"                           \
                 "rte                        \n\t");                         \
}

/// \internal Relocatable vector the yield trap uses (INT #MIOSIX_YIELD_VECTOR).
/// Vector 1 is reserved on the RX610 (HW manual table 10.4), so no peripheral
/// ever raises it.
#define MIOSIX_YIELD_VECTOR 1

/**
 * \}
 */

namespace miosix_private {

/**
 * \addtogroup Drivers
 * \{
 */

/// Synchronous trap into the scheduler, like SVC on Cortex-M and SWI on ARM7.
inline void doYield()
{
    asm volatile("int #1":::"memory");
}

inline void doDisableInterrupts()
{
    asm volatile("clrpsw i":::"memory");
}

inline void doEnableInterrupts()
{
    asm volatile("setpsw i":::"memory");
}

inline bool checkAreInterruptsEnabled()
{
    unsigned int psw;
    asm volatile("mvfc psw, %0":"=r"(psw));
    return (psw & 0x00010000) != 0; //PSW.I
}

/**
 * \}
 */

} //namespace miosix_private

#endif //PORTABILITY_IMPL_H
