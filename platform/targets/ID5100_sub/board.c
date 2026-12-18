/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 SUB CPU board: the pins sub_rf.c drives, the safe levels at reset
 * and the way back into Icom's loader.
 */
#include "board.h"
#include "h8s2010x.h"
#include "h8s_drivers.h"
#include "hwconfig.h"
#include "sub_rf.h"

/** Set or clear bits of a port with interrupts masked (the burst
 *  interrupt writes port B too). */
static void portWrite(volatile uint8_t *pdr, uint8_t mask, uint8_t bits)
{
    uint8_t ccr = h8s_irqSave();
    *pdr = (uint8_t)((*pdr & (uint8_t)~mask) | (bits & mask));
    h8s_irqRestore(ccr);
}

void board_safePins(void)
{
    /* The stock app's port image (0x426C): rails and SCTXI off, PLL lines
     * and latches low, both speakers muted, squelch gates closed, the D/As
     * at 0 (dac_init()), SCACK high. Data before direction. */
    PDR1 = 0x00;
    PCR1 = 0xC8;
    PDR2 = 0x84;
    PCR2 = 0x98;
    PDR3 = 0x00;
    PCR3 = 0x3F;
    PDR5 = 0x80;
    PCR5 = 0xFB;
    PDR6 = 0x00;
    PCR6 = 0x03;
    PDR8 = 0x00;
    PCR8 = 0x00;
    PDRA = 0x00;
    PCRA = 0xF0;
    PDRB = 0x3D;
    PCRB = 0xFF;
    PDRJ = 0x00;
    PCRJ = 0x00;
}

void board_pllWord(uint8_t pll, uint32_t word, uint8_t bits)
{
    (void)pll; /* one data and clock line to both chips */

    while (bits-- > 0) {
        if (word & (1UL << bits))
            PDR3 |= P3_PLLDATA;
        else
            PDR3 &= (uint8_t)~P3_PLLDATA;

        PDR3 |= P3_PLLCK;
        PDR3 &= (uint8_t)~P3_PLLCK;
    }

    PDR3 &= (uint8_t)~P3_PLLDATA;
}

void board_pllLatch(uint8_t pll)
{
    const uint8_t le = (pll == SUB_PLL_A) ? P3_L_PLLSTB : P3_R_PLLSTB;

    /* Stock holds the latch for four bit-set instructions */
    PDR3 |= le;
    PDR3 |= le;
    PDR3 |= le;
    PDR3 |= le;
    PDR3 &= (uint8_t)~le;
}

static uint8_t pick(uint8_t reg, uint8_t from, uint8_t to)
{
    return (reg & from) ? to : 0;
}

void board_routing(const uint8_t r[4])
{
    /* Register 0x18 */
    portWrite(&PDR6, P6_MIC1 | P6_MAIN_DASEL,
              pick(r[0], 0x01, P6_MIC1) | pick(r[0], 0x02, P6_MAIN_DASEL));
    portWrite(&PDR2, P2_BTMICSW | P2_MIC2,
              pick(r[0], 0x04, P2_BTMICSW) | pick(r[0], 0x08, P2_MIC2));

    /* Register 0x19 */
    portWrite(&PDRA, PA_PLAY | PA_MICMUTE | PA_VRX_RPT | PA_URX_RPT,
              (uint8_t)((r[1] & 0x0F) << 4));
    portWrite(&PDR3, P3_R_DASEL | P3_FMREC_SEL,
              pick(r[1], 0x10, P3_R_DASEL) | pick(r[1], 0x20, P3_FMREC_SEL));

    /* Register 0x1A */
    portWrite(&PDR5,
              P5_AF_SW | P5_AF_RSW | P5_L_DASEL | P5_L_RMUTE | P5_R_RMUTE
                  | P5_DTCS_SEL,
              pick(r[2], 0x01, P5_AF_SW) | pick(r[2], 0x02, P5_AF_RSW)
                  | pick(r[2], 0x04, P5_L_DASEL) | pick(r[2], 0x08, P5_L_RMUTE)
                  | pick(r[2], 0x10, P5_R_RMUTE)
                  | pick(r[2], 0x20, P5_DTCS_SEL));

    /* Register 0x1B */
    portWrite(&PDRB,
              PB_CLSFT1 | PB_CLSFT2 | PB_CLSFT3 | PB_L_AFMUTE | PB_R_AFMUTE,
              (uint8_t)(r[3] & 0x1F));
    portWrite(&PDR5, P5_DCSFT, pick(r[3], 0x20, P5_DCSFT));
}

void board_refc(const uint8_t refc[2])
{
    dac_set(0, refc[0]);
    dac_set(1, refc[1]);
}

void board_rails(uint8_t rails)
{
    /* Stock order (0x52EE): VTX_C, UTX_C, then SCTXI */
    portWrite(&PDR1, P1_VTX_C, (rails == 1) ? P1_VTX_C : 0);
    portWrite(&PDR1, P1_UTX_C, (rails == 2) ? P1_UTX_C : 0);
    portWrite(&PDR1, P1_SCTXI, (rails != 0) ? P1_SCTXI : 0);
}

bool board_sctxs(void)
{
    return (PDR1 & P1_SCTXS) != 0;
}

bool board_sctrg(void)
{
    return (PDR1 & P1_SCTRG) != 0;
}

void board_attention(bool on)
{
    portWrite(&PDR2, P2_TXD, on ? 0 : P2_TXD);
}

void board_ready(bool ready)
{
    portWrite(&PDRB, PB_SCACK, ready ? PB_SCACK : 0);
}

extern void h8s_jump(uint32_t addr) __attribute__((noreturn));

void board_enterLoader(void)
{
    (void)h8s_irqSave();

    /* The rails first, whatever else happens */
    PDR1 &= (uint8_t)~(P1_VTX_C | P1_UTX_C | P1_SCTXI);
    PDR3 &= (uint8_t)~(P3_L_PLLSTB | P3_R_PLLSTB | P3_PLLCK | P3_PLLDATA);

    /* The loader does not kick the watchdog, and polls the SCI itself:
     * leave SCI3_2 as the stock app does between frames (external clock,
     * clocked synchronous, P26/P27 GPIO, TXD high, SCACK high), no DTC,
     * no interrupt sources (the loader masks the CPU's) */
    wdt_stop();
    DTCERC = 0;
    TRCIER = 0;
    IER = 0;
    SCR3_2 = SCR3_CKE1;
    SMR_2 = 0x80;
    PMR2 = (uint8_t)((PMR2 | 0x20) & ~0xC0);
    PDR2 |= P2_TXD;
    PDRB |= PB_SCACK;

    h8s_jump(BOOT_LOADER_ENTRY);
}

void h8s_earlyEscape(void)
{
    /* Before anything else (no RAM used): SCTRG held low by the main across
     * the reset release means "into the loader". P11 is an input at reset. */
    if (PDR1 & P1_SCTRG)
        return;

    /* Time the hold on Timer RC's free-running count, phi/4 */
    MSTCR3 &= (uint8_t)~0x20;
    TRCCR1 = 0x20;
    TRCMR |= 0x80;

    uint32_t elapsed = 0;
    uint16_t last = TRCCNT;
    const uint32_t hold = (uint32_t)ESCAPE_HOLD_MS * 4915UL;

    while (elapsed < hold) {
        if (PDR1 & P1_SCTRG) {
            TRCMR &= (uint8_t)~0x80;
            return;
        }

        const uint16_t now = TRCCNT;
        elapsed += (uint16_t)(now - last);
        last = now;
    }

    board_enterLoader();
}
