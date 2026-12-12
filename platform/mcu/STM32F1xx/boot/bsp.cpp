/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/***********************************************************************
* bsp.cpp Part of the Miosix Embedded OS.
* Board support package, this file initializes hardware.
************************************************************************/

#include "interfaces/bsp.h"
#include <kernel/kernel.h>
#include <kernel/sync.h>
#include "../drivers/USART3.h"

namespace miosix
{

//
// Initialization
//

void IRQbspInit()
{
    /*
     * Clock all the GPIO ports and AFIO. AFIO->MAPR is left at its reset
     * value, which keeps the SWJ (JTAG + SWD) debug port enabled: never
     * disable it, SWD is the only recovery path on boards without a
     * bootloader.
     */
    RCC->APB2ENR |= RCC_APB2ENR_AFIOEN | RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPBEN
                  | RCC_APB2ENR_IOPCEN | RCC_APB2ENR_IOPDEN
                  | RCC_APB2ENR_IOPEEN;
    RCC_SYNC();

#ifdef STM32F1_ENABLE_DBG
    usart3_init(115200);
    usart3_IRQwrite("starting...\r\n");
#endif

    // Configure SysTick
    SysTick->LOAD = SystemCoreClock / miosix::TICK_FREQ;
}

void bspInit2()
{
}

//
// Shutdown and reboot
//

void shutdown()
{
    reboot();
}

void reboot()
{
    disableInterrupts();
    miosix_private::IRQsystemReboot();
}

} //namespace miosix
