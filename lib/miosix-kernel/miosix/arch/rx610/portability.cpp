/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Miosix port to the Renesas RX610 (RXv1), big-endian data.
 */

#include "interfaces/portability.h"
#include "interfaces/arch_registers.h"
#include "kernel/kernel.h"
#include "kernel/error.h"
#include "interfaces/bsp.h"
#include "kernel/scheduler/scheduler.h"
#include "kernel/scheduler/tick_interrupt.h"

/*
 * Kernel interrupts. Both are entered through the INTB table (startup sets
 * INTB): vector 28 is the CMT0 compare match used as the tick, vector
 * MIOSIX_YIELD_VECTOR is the INT #1 trap of doYield(). Neither nests: the
 * RX clears PSW.I on acceptance and RTE restores it.
 */

extern "C" void isr_vector_28() __attribute__((naked));
extern "C" void isr_vector_28()
{
    saveContext();
    asm volatile("bsr.a __ZN14miosix_private11ISR_preemptEv");
    restoreContext();
}

extern "C" void isr_vector_1() __attribute__((naked));
extern "C" void isr_vector_1()
{
    saveContext();
    asm volatile("bsr.a __ZN14miosix_private9ISR_yieldEv");
    restoreContext();
}

namespace miosix_private {

/**
 * \internal
 * Tick interrupt body, called by isr_vector_28 with the context saved.
 */
void ISR_preempt() __attribute__((noinline));
void ISR_preempt()
{
    IRQstackOverflowCheck();
    miosix::IRQtickInterrupt();
}

/**
 * \internal
 * Yield trap body, called by isr_vector_1 with the context saved.
 */
void ISR_yield() __attribute__((noinline));
void ISR_yield()
{
    IRQstackOverflowCheck();
    miosix::Scheduler::IRQfindNextThread();
}

void IRQstackOverflowCheck()
{
    const unsigned int watermarkSize=miosix::WATERMARK_LEN/sizeof(unsigned int);
    for(unsigned int i=0;i<watermarkSize;i++)
    {
        if(miosix::cur->watermark[i]!=miosix::WATERMARK_FILL)
            miosix::errorHandler(miosix::STACK_OVERFLOW);
    }
    if(miosix::cur->ctxsave[0] < reinterpret_cast<unsigned int>(
            miosix::cur->watermark+watermarkSize))
        miosix::errorHandler(miosix::STACK_OVERFLOW);
}

/**
 * \internal
 * Reset through the watchdog, with the stock firmware's register sequence
 * (RSTCSR reset-enable, then WTCSR/WTCNT keyed writes).
 */
void IRQsystemReboot()
{
    asm volatile("clrpsw i":::"memory");
    WDT_WTCSR=0xA5FF;
    WDT_WTCNT=0x5AFE;
    WDT_RSTCSR=0x5A5F;
    for(;;) ;
}

void initCtxsave(unsigned int *ctxsave, void *(*pc)(void *), unsigned int *sp,
        void *argv)
{
    for(unsigned int i=0;i<miosix::CTXSAVE_SIZE;i++) ctxsave[i]=0;
    //Stack is full descending: USP starts at the top of the stack
    ctxsave[0]=reinterpret_cast<unsigned int>(sp);                   //USP
    //threadLauncher(pc, argv): the RX ABI passes arguments in R1, R2
    ctxsave[1]=reinterpret_cast<unsigned int>(pc);                   //R1
    ctxsave[2]=reinterpret_cast<unsigned int>(argv);                 //R2
    ctxsave[16]=reinterpret_cast<unsigned int>(
            &miosix::Thread::threadLauncher);                        //PC
    ctxsave[17]=0x00030000; //PSW: I=1, U=1 (USP), supervisor, IPL=0
    ctxsave[18]=0x00000100; //FPSW: DN=1, as after reset
}

void IRQportableStartKernel()
{
    //CMT0 at PCLK/8 as the tick, priority 1 (all ISRs share PSW.I masking)
    SYSTEM_MSTPCRA &= ~MSTPCRA_CMT0_1;
    CMT0_CMCR=CMCR_CMIE | CMCR_CKS_PCLK8;
    CMT0_CMCOR=static_cast<uint16_t>(rx610_pclkHz()/8/miosix::TICK_FREQ-1);
    ICU_IPR_CMT0=1;
    ICU_IER(VECT_CMT0_CMI0) |= ICU_IER_BIT(VECT_CMT0_CMI0);
    CMT_CMSTR0 |= CMSTR_STR0;

    //create a temporary space to save current registers. This data is useless
    //since there's no way to stop the kernel, but we need to save it anyway.
    unsigned int s_ctxsave[miosix::CTXSAVE_SIZE];
    ctxsave=s_ctxsave;//make global ctxsave point to it
    asm volatile("setpsw i":::"memory");
    miosix::Thread::yield();
    //Never reaches here
}

void sleepCpu()
{
    //WAIT sets PSW.I and stops until an interrupt
    asm volatile("wait":::"memory");
}

} //namespace miosix_private
