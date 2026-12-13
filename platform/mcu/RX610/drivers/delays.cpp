/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Delays for the RX610: busy waits for short ones, Miosix sleeps otherwise.
 */
#include "interfaces/delays.h"
#include "interfaces/arch_registers.h"
#include <miosix.h>

namespace miosix
{
void delayUs(unsigned int useconds);
void delayMs(unsigned int mseconds);

/** Busy wait, about four ICLK cycles per loop iteration. */
void delayUs(unsigned int useconds)
{
    volatile unsigned int n = (rx610_iclkHz() / 4000000u) * useconds;
    while (n--)
        ;
}

void delayMs(unsigned int mseconds)
{
    for (unsigned int i = 0; i < mseconds; i++)
        delayUs(1000);
}
}

void delayUs(unsigned int useconds)
{
    miosix::delayUs(useconds);
}

void delayMs(unsigned int mseconds)
{
    miosix::delayMs(mseconds);
}

void sleepFor(unsigned int seconds, unsigned int mseconds)
{
    miosix::Thread::sleep((seconds * 1000) + mseconds);
}

void sleepUntil(long long timestamp)
{
    miosix::Thread::sleepUntil(timestamp);
}

long long getTick()
{
    return miosix::getTick();
}
