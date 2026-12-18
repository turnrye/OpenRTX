/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Miosix board support for the ID-5100 main unit. PCON (P55) stays low until
 * power_init() decides the radio comes on.
 */
#include "interfaces/bsp.h"
#include "interfaces/arch_registers.h"
#include "kernel/kernel.h"
#include "hwconfig.h"
#include "power.h"

namespace miosix
{

/**
 * Stock port setup (pin functions, then data before direction for P0..PH),
 * with PCON low. The SUB CPU (PH7 low) and the SC-1445 (PG1 low) stay in
 * reset until the radio driver releases them.
 */
void IRQbspInit()
{
#ifdef CONFIG_ID5100_ICLK_X8
    /* The CPU at 98.304 MHz, the 12.288 MHz crystal x8, for Codec 2: about
     * 1.3-1.5 times real time at stock's 49.152 MHz, 0.65-0.75 here
     * (analysis/codec2-rx610/RESULTS.md). Only ICK changes (SCKCR 0x01820100
     * of the boot block and stock FUN_fff2409e -> 0x00820100): PCLK stays at
     * 49.152 MHz (50 MHz max) and BCLK at 24.576 MHz (25 MHz max), so every
     * baud rate and timer stays; ICLK's limit is 100 MHz (HW manual 7.2.1).
     * After startup.S, whose loop counts assume 49.152 MHz; delayUs() and
     * the bit-banged buses (Id5100Bus.cpp) follow ICLK. */
    SYSTEM_SCKCR = SYSTEM_SCKCR & ~0x0F000000u;
#endif

    static const uint8_t pf[10] = { 0x02, 0x00, 0x00, 0x07, 0xFF,
                                    0x50, 0x8A, 0x00, 0x20, 0x06 };
    for (unsigned i = 0; i < sizeof(pf); i++)
        PORT_PF(i) = pf[i];

    static const uint8_t port[18][2] = {
        { 0x00, 0x00 }, /* P0 */
        { 0x00, 0x01 }, /* P1 */
        { 0x00, 0x00 }, /* P2 */
        { 0x00, 0x04 }, /* P3 */
        { 0x00, 0x00 }, /* P4 */
        { 0x07, 0xB7 }, /* P5 */
        { 0x03, 0x3F }, /* P6 */
        { 0x00, 0x71 }, /* P7 */
        { 0x00, 0x23 }, /* P8 */
        { 0x00, 0x00 }, /* P9 */
        { 0x00, 0xFF }, /* PA */
        { 0x00, 0xFF }, /* PB */
        { 0x00, 0x17 }, /* PC */
        { 0x00, 0x00 }, /* PD */
        { 0x00, 0x00 }, /* PE */
        { 0x00, 0x07 }, /* PF */
        { 0x00, 0xFB }, /* PG */
        { 0x25, 0xAD }, /* PH */
    };
    for (unsigned i = 0; i < 18; i++) {
        PORT_DR(i) = port[i][0];
        PORT_DDR(i) = port[i][1];
    }

    /* Input buffers: SCI1 RxD (P25), SCI5 RxD (PC6), power key, supply alarm,
     * squelch, PTT, lock */
    PORT_ICR(2) |= 0x20;
    PORT_ICR(PC) |= 0x40;
    PORT_ICR(1) |= 0x02;  /* P11 PDV */
    PORT_ICR(3) |= 0x83;  /* P30 PWRSW, P31 L_SQL, P37 R_SQL */
    PORT_ICR(8) |= 0x5C;  /* P82/P83 unlock, P84/P86 PTT */
    PORT_ICR(PH) |= 0x52; /* SUB SCRXD, SCTXI, SCACK */
}

void bspInit2()
{
}

/** Switch the radio off, as the power key does. */
void shutdown()
{
    power_off();
}

void reboot()
{
    disableInterrupts();
    miosix_private::IRQsystemReboot();
}

} // namespace miosix
