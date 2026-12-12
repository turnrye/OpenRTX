/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <interfaces/delays.h>
#include <miosix.h>

/*
 * Busy-wait delays for the STM32F1 family, timed on the DWT cycle counter so
 * that they hold for any core clock and flash wait-state setting.
 */

static void enableCycleCounter()
{
    if ((DWT->CTRL & DWT_CTRL_CYCCNTENA_Msk) != 0)
        return;

    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
}

void delayUs(unsigned int useconds)
{
    enableCycleCounter();

    const uint32_t start = DWT->CYCCNT;
    const uint32_t cycles = (SystemCoreClock / 1000000) * useconds;

    /*
     * Every iteration takes more than one cycle, so the iteration bound never
     * cuts a real delay short; it only stops the loop on cores (or emulators)
     * where the cycle counter does not run.
     */
    for (uint32_t n = 0; n < cycles; n++) {
        if ((DWT->CYCCNT - start) >= cycles)
            break;
    }
}

void delayMs(unsigned int mseconds)
{
    for (unsigned int i = 0; i < mseconds; i++)
        delayUs(1000);
}

void sleepFor(unsigned int seconds, unsigned int mseconds)
{
    unsigned int time = (seconds * 1000) + mseconds;
    miosix::Thread::sleep(time);
}

void sleepUntil(long long timestamp)
{
    miosix::Thread::sleepUntil(timestamp);
}

long long getTick()
{
    return miosix::getTick();
}
