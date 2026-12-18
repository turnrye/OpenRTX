/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Renesas H8S/20103 group (H8S/2000 CPU, advanced mode, big endian): the
 * registers this port uses. Addresses and bits from the H8S/20103R... Groups
 * User's Manual: Hardware, R01UH0185EJ0300 (section 30, register list).
 */
#ifndef H8S2010X_H
#define H8S2010X_H

#include <stdint.h>

#define REG8(a) (*(volatile uint8_t *)(a))
#define REG16(a) (*(volatile uint16_t *)(a))
#define REG32(a) (*(volatile uint32_t *)(a))

/* I/O ports: data (reads the pin when an input) and control (1 = output) */
#define PDR1 REG8(0xFFFFE0)
#define PDR2 REG8(0xFFFFE1)
#define PDR3 REG8(0xFFFFE2)
#define PDR5 REG8(0xFFFFE4)
#define PDR6 REG8(0xFFFFE5)
#define PDR8 REG8(0xFFFFE7)
#define PDRA REG8(0xFFFFE9)
#define PDRB REG8(0xFFFFEA)
#define PDRJ REG8(0xFFFFEC)
#define PCR1 REG8(0xFFFFF0)
#define PCR2 REG8(0xFFFFF1)
#define PCR3 REG8(0xFFFFF2)
#define PCR5 REG8(0xFFFFF4)
#define PCR6 REG8(0xFFFFF5)
#define PCR8 REG8(0xFFFFF7)
#define PCRA REG8(0xFFFFF9)
#define PCRB REG8(0xFFFFFA)
#define PCRJ REG8(0xFFFFFC)

/* Port modes: PMR1 b1 P11 = IRQ1; PMR2 b5/b6/b7 P25/P26/P27 = SCK3_2,
 * RXD_2, TXD_2 */
#define PMR1 REG8(0xFF0000)
#define PMR2 REG8(0xFF0001)

/* Module standby (1 = stopped) */
#define MSTCR1 REG8(0xFFFFDC) /* b3 D/A */
#define MSTCR2 REG8(0xFFFFDD) /* b6 SCI3_2 */
#define MSTCR3 REG8(0xFFFFDE) /* b5 Timer RC */

/* Interrupt controller */
#define INTCR REG8(0xFF0520)
#define IER REG8(0xFF0521)
#define ISCRL REG8(0xFF0523)
#define ISR REG8(0xFF0524)
#define IPR(n) REG8(0xFF0529 + (n)) /* IPRA..IPRJ */

/* DTC enable: DTCERC b7 RXI3_2, b6 TXI3_2 */
#define DTCERC REG8(0xFF0536)

/* SCI3_2 */
#define SMR_2 REG8(0xFF0558)
#define BRR_2 REG8(0xFF0559)
#define SCR3_2 REG8(0xFF055A)
#define TDR_2_ADDR 0xFF055BUL
#define SSR_2 REG8(0xFF055C)
#define RDR_2_ADDR 0xFF055DUL
#define RDR_2 REG8(RDR_2_ADDR)

#define SCR3_TIE 0x80
#define SCR3_RIE 0x40
#define SCR3_TE 0x20
#define SCR3_RE 0x10
#define SCR3_TEIE 0x04
#define SCR3_CKE1 0x02
#define SSR_TDRE 0x80
#define SSR_RDRF 0x40
#define SSR_OER 0x20
#define SSR_FER 0x10
#define SSR_PER 0x08

/* D/A */
#define DADR0 REG8(0xFF05D4)
#define DADR1 REG8(0xFF05D5)
#define DACR REG8(0xFF05D6) /* b6 DAOE0, b7 DAOE1 */

/* Timer RC */
#define TRCCNT REG16(0xFFFF80)
#define TRC_GRA REG16(0xFFFF82)
#define TRCMR REG8(0xFFFF8A)  /* b7 CTS: count */
#define TRCCR1 REG8(0xFFFF8B) /* b6-4 clock: 010 phi/4 */
#define TRCIER REG8(0xFFFF8C) /* b0 IMIEA */
#define TRCSR REG8(0xFFFF8D)  /* b0 IMFA */

/* Watchdog */
#define TCWD REG8(0xFFFF98)
#define TMWD REG8(0xFFFF99)
#define TCSRWD REG8(0xFFFF9A)

/* Vector numbers of the interrupts this port uses */
#define VEC_IRQ1 23
#define VEC_ERI3_2 41
#define VEC_RXI3_2 42
#define VEC_TXI3_2 43
#define VEC_TEI3_2 44
#define VEC_TRC 71
#define VEC_COUNT 109

/* The system clock the boot block sets up (X302, 19.6608 MHz) */
#define H8S_PHI_HZ 19660800UL

/** Mask interrupts, returning the CCR to restore. */
static inline uint8_t h8s_irqSave(void)
{
    uint8_t ccr;
    __asm__ volatile("stc ccr,%X0\n\torc #0x80,ccr" : "=r"(ccr)::"memory");
    return ccr;
}

/** Restore the CCR saved by h8s_irqSave(). */
static inline void h8s_irqRestore(uint8_t ccr)
{
    __asm__ volatile("ldc %X0,ccr" ::"r"(ccr) : "memory");
}

static inline void h8s_irqEnable(void)
{
    __asm__ volatile("andc #0x7f,ccr" ::: "memory");
}

#endif /* H8S2010X_H */
