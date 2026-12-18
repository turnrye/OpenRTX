/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * RX610 SCI driver (HW manual section 20). Pin functions are set by the
 * board's port setup.
 */
#include <errno.h>
#include "sci_rx610.h"
#include "interfaces/arch_registers.h"
#include "interfaces/delays.h"

#define SCI_BASE(ch) (0x00088240u + (unsigned)(ch) * 8u)
#define SCI_SMR(ch) REG8(SCI_BASE(ch) + 0u)
#define SCI_BRR(ch) REG8(SCI_BASE(ch) + 1u)
#define SCI_SCR(ch) REG8(SCI_BASE(ch) + 2u)
#define SCI_TDR(ch) REG8(SCI_BASE(ch) + 3u)
#define SCI_SSR(ch) REG8(SCI_BASE(ch) + 4u)
#define SCI_RDR(ch) REG8(SCI_BASE(ch) + 5u)
#define SCI_SCMR(ch) REG8(SCI_BASE(ch) + 6u)
#define SCI_SEMR(ch) REG8(SCI_BASE(ch) + 7u)
#define SCR_RIE 0x40u
#define SCR_TE 0x20u
#define SCR_RE 0x10u
#define SSR_TDRE 0x80u
#define SSR_RDRF 0x40u
#define SSR_ORER 0x20u
#define SSR_ERRORS 0x38u /* ORER, FER, PER */

/*
 * TDRE clears when TDR is written, RDRF when RDR is read: the RX SCI's
 * flags, unlike the H8's, need no software clearing (Renesas, RX Family /
 * H8S Family migration guide, SCI, the SSR table). Software never writes
 * either: a read-modify-write of SSR that wrote back 0 for a flag the
 * hardware set meanwhile would make the SCI send TDR's byte twice, or drop
 * the byte just received. Stock's firmware never writes them either. The
 * error flags are cleared by writing 0 to them alone, with 1 written to
 * TDRE and RDRF, which leaves them as they are.
 */
#define SSR_KEEP (SSR_TDRE | SSR_RDRF)
#define VECT_ERI(ch) (214 + 4 * (ch))
#define VECT_RXI(ch) (215 + 4 * (ch))
/* The ICU's IPRs are indexed by interrupt SOURCE GROUP, not by vector
 * number (RX610 manual 10.2.4). The SCI3 rows of the vector table
 * (manual table 10.4, /tmp/rx610_layout.txt lines 13907-13913): ERI3 =
 * vector 226 (0xFFF00388, IER1C.IEN2), RXI3 = vector 227 (0xFFF0038C,
 * IER1C.IEN3), both in group IPR 0x83 -- the same group this driver's
 * ICU_IPR(0x80 + ch) formula picks for every SCI channel. */
#define SCI_RX_PRIO 5 /* above the kernel tick: never masked */
#define RING 256      /* power of two */

struct ring {
    volatile uint8_t buf[RING];
    volatile uint16_t head;
    volatile uint16_t tail;
};

static struct ring rings[3]; /* SCI1, SCI5, SCI3 */

static struct ring *ringOf(int ch)
{
    if (ch == 1)
        return &rings[0];
    if (ch == 5)
        return &rings[1];
    if (ch == 3)
        return &rings[2];
    return 0;
}

void sci_init(int ch, uint8_t brr, uint8_t semr)
{
    SYSTEM_MSTPCRB &= ~(1u << (31 - ch));
    SCI_SCR(ch) = 0;
    SCI_SMR(ch) = 0; /* async, 8N1, PCLK/1 */
    SCI_SEMR(ch) = semr;
    SCI_BRR(ch) = brr;
    (void)SCI_SSR(ch);
    SCI_SSR(ch) = 0xC0; /* clear error flags */

    struct ring *r = ringOf(ch);
    if (r != 0) {
        r->head = r->tail = 0;
        ICU_IPR(0x80 + ch) = SCI_RX_PRIO;
        ICU_IER(VECT_RXI(ch)) |= ICU_IER_BIT(VECT_RXI(ch));
        ICU_IER(VECT_ERI(ch)) |= ICU_IER_BIT(VECT_ERI(ch));
        SCI_SCR(ch) = SCR_TE | SCR_RE | SCR_RIE;
    } else {
        SCI_SCR(ch) = SCR_TE | SCR_RE;
    }
}

void sci_initSync(int ch, uint8_t smr, uint8_t brr, uint8_t scmr, uint8_t semr)
{
    SYSTEM_MSTPCRB &= ~(1u << (31 - ch));
    SCI_SCR(ch) = 0;
    SCI_SMR(ch) = smr; /* CM set: clock-synchronous, CKS from SMR */
    SCI_SCMR(ch) = scmr;
    SCI_BRR(ch) = brr;
    SCI_SEMR(ch) = semr;
    (void)SCI_SSR(ch);
    SCI_SSR(ch) = 0xC0; /* clear error flags */
    /* One byte time at the sync bit rate before TE/RE, so the divided
     * clock settles (HW manual 20.6.2, as stock's own init does) */
    delayUs(20);

    struct ring *r = ringOf(ch);
    if (r != 0) {
        r->head = r->tail = 0;
        /* The IPR before the IER: the manual's rule (10.2.4) */
        ICU_IPR(0x80 + ch) = SCI_RX_PRIO;
        ICU_IR(VECT_RXI(ch)) = (uint8_t)~1u;
        ICU_IR(VECT_ERI(ch)) = (uint8_t)~1u;
        ICU_IER(VECT_RXI(ch)) |= ICU_IER_BIT(VECT_RXI(ch));
        ICU_IER(VECT_ERI(ch)) |= ICU_IER_BIT(VECT_ERI(ch));
        SCI_SCR(ch) = SCR_TE | SCR_RE | SCR_RIE;
    } else {
        SCI_SCR(ch) = SCR_TE | SCR_RE;
    }
}

void sci_putc(int ch, uint8_t c)
{
    for (uint32_t i = 0; i < 200000u && !(SCI_SSR(ch) & SSR_TDRE); i++)
        ;
    SCI_TDR(ch) = c;
}

int sci_tryPutc(int ch, uint8_t c)
{
    if (!(SCI_SSR(ch) & SSR_TDRE))
        return -EAGAIN;

    SCI_TDR(ch) = c;
    return 0;
}

void sci_writeSync(int ch, uint8_t c)
{
    SCI_TDR(ch) = c;
}

int sci_getc(int ch)
{
    struct ring *r = ringOf(ch);
    if ((r == 0) || (r->head == r->tail))
        return -1;

    uint8_t c = r->buf[r->tail];
    r->tail = (uint16_t)((r->tail + 1u) & (RING - 1u));
    return c;
}

int sci_pollGetc(int ch)
{
    uint8_t ssr = SCI_SSR(ch);
    if (ssr & SSR_ERRORS) {
        (void)SCI_RDR(ch);
        SCI_SSR(ch) = (uint8_t)((ssr & ~SSR_ERRORS) | SSR_KEEP);
        return (ssr & SSR_ORER) ? SCI_OVERRUN : SCI_FRAMING;
    }

    if ((ssr & SSR_RDRF) == 0)
        return -1;

    return SCI_RDR(ch);
}

__attribute__((weak)) void sci_rxHook(int ch, uint8_t c)
{
    (void)ch;
    (void)c;
}

/** Common RXI body: hook, then the ring (the byte is dropped when full). */
static void rxi(int ch)
{
    struct ring *r = ringOf(ch);
    uint8_t c = SCI_RDR(ch);

    sci_rxHook(ch, c);

    uint16_t next = (uint16_t)((r->head + 1u) & (RING - 1u));
    if (next != r->tail) {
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
    (void)SCI_RDR(ch);
    SCI_SSR(ch) = (uint8_t)((ssr & ~SSR_ERRORS) | SSR_KEEP);
}

__attribute__((interrupt)) void isr_vector_218(void) /* ERI1 */
{
    eri(1);
}

__attribute__((interrupt)) void isr_vector_226(void) /* ERI3 */
{
    eri(3);
}

__attribute__((interrupt)) void isr_vector_234(void) /* ERI5 */
{
    eri(5);
}

__attribute__((interrupt)) void isr_vector_219(void) /* RXI1 */
{
    rxi(1);
}

__attribute__((interrupt)) void isr_vector_227(void) /* RXI3 */
{
    rxi(3);
}

__attribute__((interrupt)) void isr_vector_235(void) /* RXI5 */
{
    rxi(5);
}
