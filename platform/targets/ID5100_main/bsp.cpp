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
    static const uint8_t pf[10] = {0x02, 0x00, 0x00, 0x07, 0xFF,
                                   0x50, 0x8A, 0x00, 0x20, 0x06};
    for(unsigned i = 0; i < sizeof(pf); i++)
        PORT_PF(i) = pf[i];

    static const uint8_t port[18][2] = {
        {0x00, 0x00}, {0x00, 0x01}, {0x00, 0x00}, {0x00, 0x04},  /* P0..P3 */
        {0x00, 0x00}, {0x27, 0xB7}, {0x03, 0x3F}, {0x00, 0x71},  /* P4..P7 */
        {0x00, 0x23}, {0x00, 0x00}, {0x00, 0xFF}, {0x00, 0xFF},  /* P8..PB */
        {0x00, 0x17}, {0x00, 0x00}, {0x00, 0x00}, {0x00, 0x07},  /* PC..PF */
        {0x00, 0xFB}, {0x25, 0xAD}                               /* PG, PH */
    };
    for(unsigned i = 0; i < 18; i++)
    {
        PORT_DR(i)  = port[i][0];
        PORT_DDR(i) = port[i][1];
    }

    /* Input buffers: SCI1 RxD (P25), SCI5 RxD (PC6), squelch, PTT, lock */
    PORT_ICR(2)  |= 0x20;
    PORT_ICR(PC) |= 0x40;
    PORT_ICR(3)  |= 0x82;           /* P31 L_SQL, P37 R_SQL */
    PORT_ICR(8)  |= 0x5C;           /* P82/P83 unlock, P84/P86 PTT */
    PORT_ICR(PH) |= 0x52;           /* SUB SCRXD, SCTXI, SCACK */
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

}  // namespace miosix
