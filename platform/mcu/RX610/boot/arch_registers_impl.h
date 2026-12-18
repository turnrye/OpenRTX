/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Renesas RX610 registers used by the Miosix port and the drivers, from the
 * RX610 Group Hardware Manual (R01UH0032EJ0120 rev 1.20). Registers are
 * accessed by value whatever the MDE (endian) strap.
 */
#ifndef ARCH_REGISTERS_IMPL_H
#define ARCH_REGISTERS_IMPL_H

#include <stdint.h>

#define REG8(a) (*(volatile uint8_t *)(a))
#define REG16(a) (*(volatile uint16_t *)(a))
#define REG32(a) (*(volatile uint32_t *)(a))

/* System control */
#define SYSTEM_SCKCR REG32(0x00080020u)
#define SYSTEM_MSTPCRA REG32(0x00080010u)
#define SYSTEM_MSTPCRB REG32(0x00080014u)
#define SYSTEM_MSTPCRC REG32(0x00080018u)
#define SYSTEM_SBYCR REG16(0x0008000Cu)
#define MSTPCRA_CMT0_1 (1u << 15)
#define MSTPCRA_AD(u) (1u << (23 - (u)))

/* ICU */
#define ICU_IR(v) REG8(0x00087000u + (v))
#define ICU_IER(v) REG8(0x00087200u + ((v) / 8u))
#define ICU_IER_BIT(v) ((uint8_t)(1u << ((v) % 8u)))
#define ICU_IPR(n) REG8(0x00087300u + (n))
#define ICU_IPR_CMT0 ICU_IPR(0x04)
#define ICU_IPR_IRQ(n) ICU_IPR(0x20 + (n))
#define VECT_IRQ(n) (64 + (n))

/* IRQn pins: enable, edge (IRQMD in bits 3:2), software standby release */
#define ICU_IRQER(n) REG8(0x0008C300u + (n))
#define ICU_IRQCR(n) REG8(0x0008C320u + (n))
#define ICU_SSIER REG16(0x0008C340u)
#define IRQCR_FALLING 0x04u
#define IRQCR_RISING 0x08u

/* CMT unit 0 */
#define CMT_CMSTR0 REG16(0x00088000u)
#define CMSTR_STR0 (1u << 0)
#define CMT0_CMCR REG16(0x00088002u)
#define CMT0_CMCNT REG16(0x00088004u)
#define CMT0_CMCOR REG16(0x00088006u)
#define CMCR_CMIE (1u << 6)
#define CMCR_CKS_PCLK8 0u
#define VECT_CMT0_CMI0 28
/* CMT unit 0, channel 1 */
#define CMSTR_STR1 (1u << 1)
#define CMT1_CMCR REG16(0x00088008u)
#define CMT1_CMCNT REG16(0x0008800Au)
#define CMT1_CMCOR REG16(0x0008800Cu)
#define ICU_IPR_CMT1 ICU_IPR(0x05)
#define VECT_CMT1_CMI1 29

/* Watchdog: keyed 16-bit writes */
#define WDT_WTCSR REG16(0x00088028u)
#define WDT_WTCNT REG16(0x00088028u)
#define WDT_RSTCSR REG16(0x0008802Au)

/* I/O ports: n = 0..9 for P0..P9, 10..17 for PA..PH */
#define PORT_DDR(n) REG8(0x0008C000u + (n))
#define PORT_DR(n) REG8(0x0008C020u + (n))
#define PORT_PORT(n) REG8(0x0008C040u + (n))
#define PORT_ICR(n) REG8(0x0008C060u + (n))
#define PORT_PF(n) REG8(0x0008C100u + (n))
#define PA 10
#define PB 11
#define PC 12
#define PD 13
#define PE 14
#define PF 15
#define PG 16
#define PH 17

/* Board clock: EXTAL is the board crystal, set in hwconfig.h */
#ifndef RX610_EXTAL_HZ
#define RX610_EXTAL_HZ 12288000UL
#endif

/** PCLK from SCKCR.PCK (HW manual 7.2.1: 0 = x8, 1 = x4, 2 = x2, 3 = x1). */
static inline uint32_t rx610_pclkHz(void)
{
    return RX610_EXTAL_HZ * (8UL >> ((SYSTEM_SCKCR >> 8) & 0x3UL));
}

/** ICLK from SCKCR.ICK. */
static inline uint32_t rx610_iclkHz(void)
{
    return RX610_EXTAL_HZ * (8UL >> ((SYSTEM_SCKCR >> 24) & 0x3UL));
}

#endif /* ARCH_REGISTERS_IMPL_H */
