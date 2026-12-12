/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Miosix port to the Renesas RX610: atomic operations.
 */

#ifndef ATOMIC_OPS_IMPL_H
#define ATOMIC_OPS_IMPL_H

/*
 * Single core, no LL/SC: XCHG is atomic on the RX, everything else runs with
 * PSW.I cleared and the previous PSW restored afterwards (as on ARM7).
 */

namespace miosix {

inline unsigned int rxIrqSave()
{
    unsigned int psw;
    asm volatile("mvfc psw, %0  \n\t"
                 "clrpsw i      \n\t":"=r"(psw)::"memory");
    return psw;
}

inline void rxIrqRestore(unsigned int psw)
{
    asm volatile("mvtc %0, psw"::"r"(psw):"memory","cc");
}

inline int atomicSwap(volatile int *p, int v)
{
    asm volatile("xchg [%1].l, %0":"+r"(v):"r"(p):"memory");
    return v;
}

inline void atomicAdd(volatile int *p, int incr)
{
    unsigned int s=rxIrqSave();
    *p+=incr;
    rxIrqRestore(s);
}

inline int atomicAddExchange(volatile int *p, int incr)
{
    unsigned int s=rxIrqSave();
    int result=*p;
    *p=result+incr;
    rxIrqRestore(s);
    return result;
}

inline int atomicCompareAndSwap(volatile int *p, int prev, int next)
{
    unsigned int s=rxIrqSave();
    int result=*p;
    if(result==prev) *p=next;
    rxIrqRestore(s);
    return result;
}

inline void *atomicFetchAndIncrement(void * const volatile * p, int offset,
        int incr)
{
    unsigned int s=rxIrqSave();
    void *result=*p;
    if(result!=nullptr)
    {
        auto pp=reinterpret_cast<volatile int*>(result)+offset;
        *pp+=incr;
    }
    rxIrqRestore(s);
    return result;
}

} //namespace miosix

#endif //ATOMIC_OPS_IMPL_H
