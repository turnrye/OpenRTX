/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * RX610 SCI driver (HW manual section 20). Pin functions are set by the
 * board's port setup.
 */
#include "sci_rx610.h"
#include "interfaces/arch_registers.h"

#define SCI_BASE(ch)    (0x00088240u + (unsigned) (ch) * 8u)
#define SCI_SMR(ch)     REG8(SCI_BASE(ch) + 0u)
#define SCI_BRR(ch)     REG8(SCI_BASE(ch) + 1u)
#define SCI_SCR(ch)     REG8(SCI_BASE(ch) + 2u)
#define SCI_TDR(ch)     REG8(SCI_BASE(ch) + 3u)
#define SCI_SSR(ch)     REG8(SCI_BASE(ch) + 4u)
#define SCI_RDR(ch)     REG8(SCI_BASE(ch) + 5u)
#define SCI_SEMR(ch)    REG8(SCI_BASE(ch) + 7u)
#define SCR_RIE         0x40u
#define SCR_TE          0x20u
#define SCR_RE          0x10u
#define SSR_TDRE        0x80u
#define SSR_RDRF        0x40u
#define SSR_ERRORS      0x38u       /* ORER, FER, PER */
#define VECT_ERI(ch)    (214 + 4 * (ch))
#define VECT_RXI(ch)    (215 + 4 * (ch))
#define SCI_RX_PRIO     5           /* above the kernel tick: never masked */
#define RING            256         /* power of two */

struct ring
{
    volatile uint8_t  buf[RING];
    volatile uint16_t head;
    volatile uint16_t tail;
};

static struct ring rings[2];        /* SCI1, SCI5 */

static struct ring *ringOf(int ch)
{
    if(ch == 1) return &rings[0];
    if(ch == 5) return &rings[1];
    return 0;
}

void sci_init(int ch, uint8_t brr, uint8_t semr)
{
    SYSTEM_MSTPCRB &= ~(1u << (31 - ch));
    SCI_SCR(ch)  = 0;
    SCI_SMR(ch)  = 0;               /* async, 8N1, PCLK/1 */
    SCI_SEMR(ch) = semr;
    SCI_BRR(ch)  = brr;
    (void) SCI_SSR(ch);
    SCI_SSR(ch)  = 0xC0;            /* clear error flags */

    struct ring *r = ringOf(ch);
    if(r != 0)
    {
        r->head = r->tail = 0;
        ICU_IPR(0x80 + ch) = SCI_RX_PRIO;
        ICU_IER(VECT_RXI(ch)) |= ICU_IER_BIT(VECT_RXI(ch));
        ICU_IER(VECT_ERI(ch)) |= ICU_IER_BIT(VECT_ERI(ch));
        SCI_SCR(ch) = SCR_TE | SCR_RE | SCR_RIE;
    }
    else
    {
        SCI_SCR(ch) = SCR_TE | SCR_RE;
    }
}

void sci_putc(int ch, uint8_t c)
{
    for(uint32_t i = 0; i < 200000u && !(SCI_SSR(ch) & SSR_TDRE); i++) ;
    SCI_TDR(ch) = c;
    SCI_SSR(ch) &= (uint8_t) ~SSR_TDRE;
}

static void rxi(int ch);

/**
 * Take a received byte whose interrupt never came: RDRF set with no RXI
 * request pending leaves the receiver stopped for good. Seen in QEMU on the
 * head link. RXI is masked meanwhile so the handler cannot take it too.
 */
static void recoverRx(int ch)
{
    uint8_t vect = (uint8_t) VECT_RXI(ch);
    if(((SCI_SSR(ch) & SSR_RDRF) == 0) || (ICU_IR(vect) != 0))
        return;

    ICU_IER(vect) &= (uint8_t) ~ICU_IER_BIT(vect);
    if(((SCI_SSR(ch) & SSR_RDRF) != 0) && (ICU_IR(vect) == 0))
        rxi(ch);
    ICU_IER(vect) |= ICU_IER_BIT(vect);
}

int sci_getc(int ch)
{
    struct ring *r = ringOf(ch);
    if(r == 0)
        return -1;

    if(r->head == r->tail)
        recoverRx(ch);

    if(r->head == r->tail)
        return -1;

    uint8_t c = r->buf[r->tail];
    r->tail = (uint16_t) ((r->tail + 1u) & (RING - 1u));
    return c;
}

__attribute__((weak)) void sci_rxHook(int ch, uint8_t c)
{
    (void) ch;
    (void) c;
}

/** Common RXI body: hook, then the ring (the byte is dropped when full). */
static void rxi(int ch)
{
    struct ring *r = ringOf(ch);
    uint8_t c = SCI_RDR(ch);
    SCI_SSR(ch) &= (uint8_t) ~SSR_RDRF;

    sci_rxHook(ch, c);

    uint16_t next = (uint16_t) ((r->head + 1u) & (RING - 1u));
    if(next != r->tail)
    {
        r->buf[r->head] = c;
        r->head = next;
    }
}

/**
 * Common ERI body: a receive error (overrun, framing, parity) stops the
 * receiver until its flag is cleared, so clear it and drop the byte.
 */
static void eri(int ch)
{
    uint8_t ssr = SCI_SSR(ch);
    (void) SCI_RDR(ch);
    SCI_SSR(ch) = (uint8_t) (ssr & ~(SSR_ERRORS | SSR_RDRF));
}

__attribute__((interrupt)) void isr_vector_218(void)    /* ERI1 */
{
    eri(1);
}

__attribute__((interrupt)) void isr_vector_234(void)    /* ERI5 */
{
    eri(5);
}

__attribute__((interrupt)) void isr_vector_219(void)    /* RXI1 */
{
    rxi(1);
}

__attribute__((interrupt)) void isr_vector_235(void)    /* RXI5 */
{
    rxi(5);
}
