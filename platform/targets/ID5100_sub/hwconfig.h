/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Icom ID-5100 SUB CPU (IC303, R4F20102, H8S/20103 group): its pins, from
 * the service manual's pin list and schematic and the stock firmware
 * (sub-cpu-study.md 3.2).
 */
#ifndef HWCONFIG_H
#define HWCONFIG_H

/* Port 1 */
#define P1_SCTRG 0x02 /* P11/IRQ1 in: the main's frame (burst) strobe */
#define P1_SCTXS 0x04 /* P12 in: the main's TX key line */
#define P1_SCTXI 0x08 /* P13 out: TX active echo */
#define P1_VTX_C 0x40 /* P16 out: VHF PA rail */
#define P1_UTX_C 0x80 /* P17 out: UHF PA rail */

/* Port 2 */
#define P2_BTMICSW 0x08 /* P23 */
#define P2_MIC2 0x10    /* P24 */
#define P2_TXD 0x80     /* P27/TXD_2: the main's SCRXD */

/* Port 3: the PLLs (through IC200 to both MB15A02s) and two switches */
#define P3_L_PLLSTB 0x01  /* P30: PLL A latch */
#define P3_PLLDATA 0x02   /* P31 */
#define P3_PLLCK 0x04     /* P32 */
#define P3_R_PLLSTB 0x08  /* P33: PLL B latch */
#define P3_R_DASEL 0x10   /* P34 */
#define P3_FMREC_SEL 0x20 /* P35 */

/* Port 5 */
#define P5_AF_SW 0x01    /* P50: external speaker */
#define P5_AF_RSW 0x02   /* P51 */
#define P5_L_DASEL 0x08  /* P53 */
#define P5_L_RMUTE 0x10  /* P54: low mutes */
#define P5_R_RMUTE 0x20  /* P55 */
#define P5_DTCS_SEL 0x40 /* P56 */
#define P5_DCSFT 0x80    /* P57 */

/* Port 6 */
#define P6_MIC1 0x01       /* P60 */
#define P6_MAIN_DASEL 0x02 /* P61: the modulator from the DSP */

/* Port A */
#define PA_PLAY 0x10    /* PA4 */
#define PA_MICMUTE 0x20 /* PA5 */
#define PA_VRX_RPT 0x40 /* PA6 */
#define PA_URX_RPT 0x80 /* PA7 */

/* Port B (PB6/PB7 are DA0/DA1: L_REFC, R_REFC) */
#define PB_CLSFT1 0x01   /* PB0 */
#define PB_CLSFT2 0x02   /* PB1 */
#define PB_CLSFT3 0x04   /* PB2: the SUB's own clock shift */
#define PB_L_AFMUTE 0x08 /* PB3: high mutes */
#define PB_R_AFMUTE 0x10 /* PB4 */
#define PB_SCACK 0x20    /* PB5 out: ready (high) / receiving (low) */

/* Icom's boot block: its update loader, entered with interrupts masked */
#define BOOT_LOADER_ENTRY 0x160AUL

/* Reset escape: SCTRG held low this long across the reset release */
#define ESCAPE_HOLD_MS 50

#endif /* HWCONFIG_H */
