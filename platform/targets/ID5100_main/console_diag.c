/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Diagnostic for the ID-5100 main unit's [DATA] console, built only with
 * -Did5100_console_diag=true and called before anything else in main().
 *
 * The console is silent on hardware while it works in QEMU, where the SCI
 * model ignores pin function, module stop and baud. This proves, in order:
 *
 *  1. that main() is reached at all: PCON is blinked five times, which shows
 *     on the head jack's 8 V rail (and on the display, if one is attached);
 *  2. which baud rate divisor the SCI5 really needs: the same line is printed
 *     at every candidate BRR/SEMR pair, in a loop, each behind a marker naming
 *     the pair. Whichever marker reads cleanly at 38400 is the answer.
 *
 * The candidates cover an SCI clock of 12.288 to 98.304 MHz, with and without
 * SEMR's baud-rate-generator double-speed bit: for 38400, BRR is
 * clock/(32*(BRR+1)) normally and clock/(16*(BRR+1)) in double-speed mode, so
 * (0x13, 0x10) is the stock pair, (0x27, 0x00) is four times the clock, and so
 * on. It never returns: this is a probe, not a radio.
 */

#include "interfaces/arch_registers.h"

#define SCI5_BASE 0x00088268u /* 0x88240 + 5 * 8, as sci_rx610.c */
#define SCI5_SMR REG8(SCI5_BASE + 0u)
#define SCI5_BRR REG8(SCI5_BASE + 1u)
#define SCI5_SCR REG8(SCI5_BASE + 2u)
#define SCI5_TDR REG8(SCI5_BASE + 3u)
#define SCI5_SSR REG8(SCI5_BASE + 4u)
#define SCI5_SEMR REG8(SCI5_BASE + 7u)

#define SCR_TE 0x20u
#define SSR_TDRE 0x80u

/* PCON, P55: the rails, the [DATA] transceiver and the head's 8 V */
#define P5_DDR REG8(0x0008C005u)
#define P5_DR REG8(0x0008C025u)

#define MSTPCRB_SCI5 (1u << 26)

struct candidate {
    uint8_t brr;
    uint8_t semr;
};

/*
 * Every pair that gives 38400 for some SCI clock from 12.288 to 98.304 MHz.
 * The stock pair (0x13, 0x10) is first: if the console is merely mis-set-up
 * elsewhere, it answers here.
 */
static const struct candidate candidates[] = {
    { 0x13, 0x10 }, /* 12.288 MHz, double speed (the stock pair) */
    { 0x13, 0x00 }, /* 24.576 MHz, normal */
    { 0x27, 0x10 }, /* 24.576 MHz, double speed */
    { 0x09, 0x00 }, /* 12.288 MHz, normal */
    { 0x27, 0x00 }, /* 49.152 MHz, normal */
    { 0x4F, 0x10 }, /* 49.152 MHz, double speed */
    { 0x4F, 0x00 }, /* 98.304 MHz, normal */
    { 0x9F, 0x10 }, /* 98.304 MHz, double speed */
};

static void delay()
{
    /* Long enough to see a blink and to separate the markers; the exact
     * duration does not matter for a probe. */
    for (volatile uint32_t i = 0; i < 6000000u; i++)
        ;
}

static void putc5(uint8_t c)
{
    for (uint32_t i = 0; i < 400000u; i++) {
        if (SCI5_SSR & SSR_TDRE)
            break;
    }
    SCI5_TDR = c;
    /* TDRE clears with the TDR write: never written (sci_rx610.c) */
}

static void puts5(const char *s)
{
    while (*s != '\0')
        putc5((uint8_t)*s++);
}

static void hex(uint8_t v)
{
    static const char digits[] = "0123456789ABCDEF";

    putc5((uint8_t)digits[v >> 4]);
    putc5((uint8_t)digits[v & 0x0Fu]);
}

void console_diag(void)
{
    /* 1. Prove main() runs: blink PCON, visible on pin 6 of the head jack. */
    P5_DDR |= 0x20u;
    for (int i = 0; i < 5; i++) {
        P5_DR |= 0x20u;
        delay();
        P5_DR &= (uint8_t)~0x20u;
        delay();
    }

    /* Leave the rails on: the [DATA] transceiver runs from them. */
    P5_DR |= 0x20u;

    SYSTEM_MSTPCRB &= ~MSTPCRB_SCI5;

    /* 2. Which divisor does this SCI really need? */
    for (;;) {
        for (unsigned i = 0; i < sizeof(candidates) / sizeof(candidates[0]);
             i++) {
            SCI5_SCR = 0;
            SCI5_SMR = 0x00; /* async, 8N1, PCLK/1 */
            SCI5_SEMR = candidates[i].semr;
            SCI5_BRR = candidates[i].brr;
            (void)SCI5_SSR;
            SCI5_SSR = 0xC0;
            SCI5_SCR = SCR_TE;

            delay();

            puts5("\r\n\r\n### BRR ");
            hex(candidates[i].brr);
            puts5(" SEMR ");
            hex(candidates[i].semr);
            puts5(" ###\r\n");
            puts5("ID-5100 main: OpenRTX console diagnostic\r\n");
            puts5("the quick brown fox jumps over the lazy dog 0123456789\r\n");
        }
    }
}
