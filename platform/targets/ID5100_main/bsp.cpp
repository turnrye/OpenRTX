/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Miosix board support for the ID-5100 main unit. The startup code has
 * already driven PCON (P55) high so the radio's supply rails stay on.
 */
#include "interfaces/bsp.h"
#include "interfaces/arch_registers.h"
#include "kernel/kernel.h"
#include "hwconfig.h"

namespace miosix
{

/**
 * Stock port setup (pin functions, then data before direction for P0..PH),
 * keeping PCON high. The SUB CPU (PH7 low) and the SC-1445 (PG1 low) stay in
 * reset until the radio driver releases them.
 */
void IRQbspInit()
{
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
        { 0x27, 0xB7 }, /* P5 */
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

    /* Input buffers: SCI1 RxD (P25), SCI5 RxD (PC6), squelch, PTT, lock */
    PORT_ICR(2) |= 0x20;
    PORT_ICR(PC) |= 0x40;
    PORT_ICR(3) |= 0x82;  /* P31 L_SQL, P37 R_SQL */
    PORT_ICR(8) |= 0x5C;  /* P82/P83 unlock, P84/P86 PTT */
    PORT_ICR(PH) |= 0x52; /* SUB SCRXD, SCTXI, SCACK */
}

void bspInit2()
{
}

/** Drop the main supply rails (PCON low) and reset through the watchdog. */
void shutdown()
{
    disableInterrupts();
    PORT_DR(5) &= static_cast<uint8_t>(~0x20u);
    miosix_private::IRQsystemReboot();
}

void reboot()
{
    disableInterrupts();
    miosix_private::IRQsystemReboot();
}

} // namespace miosix
