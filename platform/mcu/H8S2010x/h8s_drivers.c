/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * H8S/20103 group drivers, see h8s_drivers.h. The SCI3_2 and Timer RC set-up
 * follows the register use of the ID-5100's stock SUB firmware.
 */
#include "h8s_drivers.h"
#include "h8s2010x.h"

/* ---- Watchdog ---------------------------------------------------------- */

/*
 * TCSRWD is written whole (MOV only). 0x97: TCSRWE on (B4WI 0); 0xA3: TMWI
 * cleared under TCSRWE, so TMWD takes a write; 0x87: TCSRWE off again.
 * TMWD takes its clock select and then the select inverted, low nibble.
 */
static void wdtClock(uint8_t cks)
{
    TCSRWD = 0x97;
    TCSRWD = 0xA3;
    TMWD = (uint8_t)(0xF0 | cks);
    TMWD = (uint8_t)(0xF0 | (~cks & 0x0F));
    TCSRWD = 0x87;
}

void wdt_start(void)
{
    TCSRWD = 0x67;  /* B6WI 0, TCWE 1: the counter takes writes */
    TCWD = 0;
    wdtClock(0x0F); /* phi/8192 */
}

void wdt_kick(void)
{
    TCWD = 0;
}

void wdt_stop(void)
{
    wdtClock(0x07); /* clock input prohibited */
}

/* ---- Tick on Timer RC -------------------------------------------------- */

/* phi/4 = 4.9152 MHz: 4915 counts a millisecond (stock: 0x999, 0.5 ms) */
#define TRC_PER_MS 4915u
#define TRC_PER_US_Q8 1258u /* 4.9152 * 256 */

static volatile uint32_t ticks;

__attribute__((weak)) void tick_hook(void)
{
}

void tick_init(void)
{
    MSTCR3 &= (uint8_t)~0x20;
    TRCCR1 = 0x20;           /* phi/4 */
    TRC_GRA = (uint16_t)(TRCCNT + TRC_PER_MS);
    TRCMR |= 0x80;           /* count */
    TRCSR &= (uint8_t)~0x01; /* IMFA */
    TRCIER |= 0x01;          /* compare match A interrupt */
}

uint32_t tick_ms(void)
{
    uint8_t ccr = h8s_irqSave();
    uint32_t t = ticks;
    h8s_irqRestore(ccr);
    return t;
}

void tick_delayUs(uint16_t us)
{
    const uint16_t start = TRCCNT;
    const uint32_t span = ((uint32_t)us * TRC_PER_US_Q8) >> 8;

    while ((uint16_t)(TRCCNT - start) < (uint16_t)span)
        ;
}

void h8s_trc(void)
{
    TRC_GRA = (uint16_t)(TRC_GRA + TRC_PER_MS);
    TRCSR &= (uint8_t)~0x01;
    ticks++;
    tick_hook();
}

/* ---- D/A --------------------------------------------------------------- */

void dac_init(void)
{
    MSTCR1 &= (uint8_t)~0x08;
    DADR0 = 0;
    DACR |= 0x40;
    DADR1 = 0;
    DACR |= 0x80;
}

void dac_set(uint8_t ch, uint8_t value)
{
    if (ch == 0)
        DADR0 = value;
    else
        DADR1 = value;
}

/* ---- SCI3_2, clocked synchronous slave, by DTC ------------------------- */

/*
 * The DTC's register information for RXI3_2 and TXI3_2 sits where the boot
 * block's DTC vector table points (0x0454/0x0456 -> 0xEF68/0xEF74): the
 * linker script reserves it. Each is MRA|SAR, MRB|DAR, CRA, CRB.
 * MRA 0x20: source fixed, destination incremented, normal mode, bytes;
 * 0x80 the other way. MRB 0: a CPU interrupt when the count runs out.
 */
#define DTC_RX ((volatile uint32_t *)0xFFEF68UL)
#define DTC_TX ((volatile uint32_t *)0xFFEF74UL)
#define DTCE_RXI2 0x80
#define DTCE_TXI2 0x40

static volatile uint16_t armed;
static volatile bool overrun;

void sci2_init(void)
{
    MSTCR2 &= (uint8_t)~0x40;
    PMR2 = (uint8_t)((PMR2 | 0x20) & ~0xC0); /* SCK3_2 in; P26/P27 GPIO */
    SCR3_2 = SCR3_CKE1;                      /* external clock */
    SMR_2 = 0x80;                            /* clocked synchronous */
}

void sci2_arm(const uint8_t *tx, uint8_t *rx, uint16_t n)
{
    armed = n;
    overrun = false;

    DTC_RX[0] = (0x20UL << 24) | RDR_2_ADDR;
    DTC_RX[1] = (uint32_t)rx & 0x00FFFFFFUL;
    DTC_RX[2] = (uint32_t)n << 16;
    DTC_TX[0] = (0x80UL << 24) | ((uint32_t)tx & 0x00FFFFFFUL);
    DTC_TX[1] = TDR_2_ADDR;
    DTC_TX[2] = (uint32_t)n << 16;

    /* Leftover flags would stop the receiver */
    (void)SSR_2;
    SSR_2 = (uint8_t)(SSR_2 & ~(SSR_OER | SSR_FER | SSR_PER));
    (void)RDR_2;

    DTCERC |= DTCE_RXI2 | DTCE_TXI2;
    PMR2 |= 0xC0; /* RXD_2, TXD_2 */
    /* Transmitter and receiver on with one write (HM 21.4.5); TXI at once
     * moves the first bytes to TDR and TSR before the master clocks */
    SCR3_2 = SCR3_CKE1 | SCR3_TIE | SCR3_RIE | SCR3_TE | SCR3_RE;
}

uint16_t sci2_stop(bool *error)
{
    SCR3_2 = SCR3_CKE1;
    DTCERC &= (uint8_t)~(DTCE_RXI2 | DTCE_TXI2);
    PMR2 &= (uint8_t)~0xC0;

    const uint16_t left = (uint16_t)(DTC_RX[2] >> 16);
    uint16_t got = (uint16_t)(armed - left);
    if (got > armed)
        got = armed;

    *error = overrun || ((SSR_2 & SSR_OER) != 0);
    SSR_2 = (uint8_t)(SSR_2 & ~(SSR_OER | SSR_FER | SSR_PER));
    armed = 0;

    return got;
}

void sci2_rxIrq(void)
{
    /* The count ran out (the DTC handed the last byte on), or an overrun */
    if (SSR_2 & SSR_OER)
        overrun = true;

    SCR3_2 &= (uint8_t)~SCR3_RIE;
}

void sci2_txIrq(void)
{
    /* The last byte went to TDR: no more requests */
    SCR3_2 &= (uint8_t)~SCR3_TIE;
}

void h8s_sciRx(void)
{
    sci2_rxIrq();
}

void h8s_sciTx(void)
{
    sci2_txIrq();
}
