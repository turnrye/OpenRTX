/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * OpenRTX's RAM flasher for the ID-5100 SUB CPU (Renesas R4F20102,
 * H8S/20103 group, H8S/2000 core, advanced mode).
 *
 * Icom's boot block loader downloads this to RAM 0xFFE0FC, erases the
 * application area 0x4000-0x17FFF and jumps here with interrupts masked and
 * SCI3_2 set up as a clocked-synchronous slave on the main unit's link. It
 * then takes the commands in sub_flasher_proto.h, one byte at a time over
 * the link's handshake, until the main unit resets the SUB (SCRES).
 *
 * What it can do to the flash is program 256-byte pages inside
 * 0x4000-0x17FFF that read erased, and compute a CRC-32. It has no erase
 * and no way to reach the boot block (0x0000-0x3FFF): an address outside
 * the application area is refused here as well as on the main unit.
 *
 * The flash sequences are the hardware manual's (R01UH0185EJ0300, section
 * 7.6: EW0 mode, word commands, H'4141 program, H'5050 clear status,
 * FLMCR1 at H'FF0660, FLMSTR at H'FF0663). The pins are the SUB's end of
 * the main unit's port H link: P25/SCK3_2 SCSCK, P26/RXD_2 SCTXD (from the
 * main), P27/TXD_2 SCRXD (to the main), P11 SCTRG, PB5 SCACK.
 *
 * Build: sub_flasher/build.sh (h8300-elf-gcc), which also regenerates
 * sub_flasher_blob.h for the main unit.
 */
#include <stdint.h>
#include "sub_flasher_proto.h"

#define REG8(a) (*(volatile uint8_t *)(a))

/* I/O ports (HM section 10), in the 8-bit absolute area: the linker
 * script gives their addresses, the attribute the short instructions */
#define IO8 extern volatile uint8_t __attribute__((eightbit_data))
IO8 PDR1;   /* H'FFFFE0, P11: SCTRG, input */
IO8 PDR2;   /* H'FFFFE1, P26: SCTXD input, P27: SCRXD output */
IO8 PDRB;   /* H'FFFFEA, PB5: SCACK output */
IO8 MSTCR2; /* H'FFFFDD */
#define PMR2 REG8(0xFF0001UL) /* P25-P27: port or SCI3_2 pin */

/* SCI3_2 (HM section 21) */
#define SMR REG8(0xFF0558UL)
#define SCR3 REG8(0xFF055AUL)
#define TDR REG8(0xFF055BUL)
#define SSR REG8(0xFF055CUL)
#define RDR REG8(0xFF055DUL)

/* Flash (HM section 7) */
#define FLMCR1 REG8(0xFF0660UL)
#define FLMSTR REG8(0xFF0663UL)

#define SCTRG 0x02 /* PDR1 */
#define SCTXD 0x40 /* PDR2: the main's data, low = grant */
#define SCRXD 0x80 /* PDR2: ours, low = request */
#define SCACK 0x20 /* PDRB */

#define PMR2_SCK 0x20
#define PMR2_RXD 0x40
#define PMR2_TXD 0x80

#define SCR3_TE 0x20
#define SCR3_RE 0x10
#define SCR3_CKE1 0x02 /* clocked mode: SCK is the clock input */

#define SSR_TDRE 0x80
#define SSR_RDRF 0x40
#define SSR_ERRS 0x38 /* OER, FER, PER */
#define SSR_TEND 0x04

#define FMLBD 0x08
#define FMWUS 0x04
#define FMCMDEN 0x01
#define FMEBSF 0x20
#define FMPRSF 0x08
#define FMRDY 0x01

/* Long enough for a word program (tens of microseconds) many times over */
#define READY_LOOPS 200000UL

/* State outside the downloaded image, above the loader's erase table */
struct state {
    uint8_t buf[6 + SUBF_PAGE]; /* a command's args */
    uint16_t crc;               /* of the bytes received or sent */
    uint8_t bad;                /* a receive error in this command */
    uint8_t rxErrors;
};
/* At H'FFE700 (the linker script), in the 16-bit absolute area */
extern struct state ST __attribute__((tiny_data));

void flasherMain(void) __attribute__((noreturn));

/* The loader jumps here (0xFFE0FC): a fresh stack, then the C code */
__asm__(".pushsection .text.entry,\"ax\"\n"
        ".global _entry\n"
        "_entry:\n"
        "    orc #0x80,ccr\n"
        "    mov.l #0xffff80,er7\n"
        "    jmp @_flasherMain\n"
        ".popsection\n");

/** CRC-16/CCITT-FALSE, one byte more. */
static void crcByte(uint8_t b)
{
    uint16_t c = ST.crc ^ (uint16_t)((uint16_t)b << 8);
    for (uint8_t i = 0; i < 8; i++)
        c = (c & 0x8000U) ? (uint16_t)((c << 1) ^ 0x1021U)
                          : (uint16_t)(c << 1);
    ST.crc = c;
}

/**
 * Take one byte if the main has started a transfer (SCTRG low): drop
 * SCACK, let the main clock it in, pick it up once SCTRG rises.
 *
 * @return 0 with a byte, 1 for no transfer, 2 for a receive error.
 */
static uint8_t rxTry(uint8_t *b)
{
    if (PDR1 & SCTRG)
        return 1;

    PMR2 |= PMR2_RXD;
    SCR3 |= SCR3_RE;
    PDRB &= (uint8_t)~SCACK;
    while (!(PDR1 & SCTRG))
        ;

    const uint8_t s = SSR;
    uint8_t ret = 2;
    if (s & SSR_RDRF) {
        *b = RDR;
        ret = 0;
    }
    if (s & SSR_ERRS) {
        SSR = (uint8_t)~(SSR_ERRS | 0x01);
        ret = 2;
    }

    PDRB |= SCACK;
    SCR3 &= (uint8_t)~SCR3_RE;
    PMR2 &= (uint8_t)~PMR2_RXD;
    return ret;
}

/** Wait for a byte, add it to the CRC; an error taints the command. */
static uint8_t rxByte(void)
{
    uint8_t b = 0;
    uint8_t r;
    while ((r = rxTry(&b)) == 1)
        ;
    if (r != 0) {
        ST.bad = 1;
        ST.rxErrors++;
    }
    crcByte(b);
    return b;
}

/**
 * Send one byte, added to the CRC: SCRXD low asks, the main grants with
 * SCTXD low and clocks it out. A transfer the main starts instead is taken
 * and dropped (it cannot be a command: the main waits for this reply).
 */
static void txByte(uint8_t b)
{
    crcByte(b);
    for (;;) {
        while (!(PDR2 & SCTXD))
            ;
        PDR2 &= (uint8_t)~SCRXD;
        for (;;) {
            if (!(PDR2 & SCTXD))
                goto granted;
            if (!(PDR1 & SCTRG)) {
                uint8_t d;
                PDR2 |= SCRXD;
                rxTry(&d);
                break;
            }
        }
    }

granted:
    PMR2 |= PMR2_TXD;
    SCR3 |= SCR3_TE;
    while (!(SSR & SSR_TDRE))
        ;
    TDR = b;
    while (!(SSR & SSR_TEND))
        ;
    /* TEND comes as bit 7 starts (HM 21.4.3): TE stays on, and bit 7 on
     * TXD, until the main has clocked it in and lets go of the grant */
    while (!(PDR2 & SCTXD))
        ;
    PDR2 |= SCRXD; /* the port's level once the pin is a port again */
    SCR3 &= (uint8_t)~SCR3_TE;
    PMR2 &= (uint8_t)~PMR2_TXD;
}

/** A reply's head: 5A, op, status; then its data and replyEnd(). */
static void replyStart(uint8_t op, uint8_t status)
{
    txByte(SUBF_REPLY);
    ST.crc = 0xFFFFU;
    txByte(op);
    txByte(status);
}

static void replyEnd(void)
{
    const uint16_t c = ST.crc;
    txByte((uint8_t)(c >> 8));
    txByte((uint8_t)c);
}

static void txLong(uint32_t v)
{
    for (int8_t s = 24; s >= 0; s -= 8)
        txByte((uint8_t)(v >> s));
}

/** Software commands on: FMCMDEN and FMLBD cleared, then set (7.4.1). */
static void cmdEnable(void)
{
    FLMCR1 = FMWUS;
    FLMCR1 = FMWUS | FMLBD | FMCMDEN;
}

static uint8_t waitReady(void)
{
    for (uint32_t i = 0; i < READY_LOOPS; i++)
        if (FLMSTR & FMRDY)
            return 0;
    return 1;
}

/** Program one 4-byte word (figure 7.16); an erased word is left alone. */
static uint8_t progWord(uint32_t wa, const uint8_t *d)
{
    if ((d[0] & d[1] & d[2] & d[3]) == 0xFF)
        return SUBF_OK;

    volatile uint16_t *const w = (volatile uint16_t *)wa;
    cmdEnable();
    *w = 0x4141U;
    *w = (uint16_t)(((uint16_t)d[0] << 8) | d[1]);
    *w = (uint16_t)(((uint16_t)d[2] << 8) | d[3]);
    const uint8_t timeout = waitReady();
    const uint8_t st = FLMSTR;
    if (timeout || (st & (FMPRSF | FMEBSF))) {
        if (!timeout) {
            cmdEnable();
            *w = 0x5050U; /* clear status */
        }
        FLMCR1 = FMWUS;
        return SUBF_ERR_FLASH;
    }
    FLMCR1 = FMWUS;
    return SUBF_OK;
}

static uint8_t program(uint32_t addr, const uint8_t *d)
{
    if ((addr < SUBF_APP_START) || (addr >= SUBF_APP_END)
        || ((addr & (SUBF_PAGE - 1)) != 0))
        return SUBF_ERR_ADDR;

    const volatile uint8_t *const f = (const volatile uint8_t *)addr;
    for (uint16_t i = 0; i < SUBF_PAGE; i++)
        if (f[i] != 0xFF)
            return SUBF_ERR_BLANK;

    for (uint16_t i = 0; i < SUBF_PAGE; i += 4) {
        if (addr + i == SUBF_SIG_LAST_WORD)
            continue;
        const uint8_t st = progWord(addr + i, &d[i]);
        if (st != SUBF_OK)
            return st;
    }
    if (addr == SUBF_SIG_PAGE) {
        const uint16_t i = (uint16_t)(SUBF_SIG_LAST_WORD - SUBF_SIG_PAGE);
        const uint8_t st = progWord(SUBF_SIG_LAST_WORD, &d[i]);
        if (st != SUBF_OK)
            return st;
    }

    for (uint16_t i = 0; i < SUBF_PAGE; i++)
        if (f[i] != d[i])
            return SUBF_ERR_VERIFY;
    return SUBF_OK;
}

static uint32_t crc32(uint32_t start, uint32_t end)
{
    uint32_t c = 0xFFFFFFFFUL;
    for (uint32_t a = start; a < end; a++) {
        c ^= *(const volatile uint8_t *)a;
        for (uint8_t i = 0; i < 8; i++)
            c = (c & 1) ? (c >> 1) ^ 0xEDB88320UL : (c >> 1);
    }
    return ~c;
}

static uint32_t get24(const uint8_t *p)
{
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

void flasherMain(void)
{
    /* The loader left SCI3_2 so; set it again rather than rely on it */
    MSTCR2 &= (uint8_t)~0x40;
    SCR3 = 0;
    SMR = 0x80; /* clocked synchronous */
    SCR3 = SCR3_CKE1;
    PMR2 = (uint8_t)((PMR2 & (uint8_t)~(PMR2_RXD | PMR2_TXD)) | PMR2_SCK);
    PDR2 |= SCRXD;
    PDRB |= SCACK;
    FLMCR1 = FMWUS; /* EW0, word commands, commands off */
    ST.rxErrors = 0;

    uint8_t *const b = ST.buf;
    for (;;) {
        ST.bad = 0;
        if (rxByte() != SUBF_CMD)
            continue;

        ST.crc = 0xFFFFU;
        const uint8_t op = rxByte();
        uint16_t n = 0;
        if (op == SUBF_OP_PROGRAM)
            n = 3 + SUBF_PAGE;
        else if (op == SUBF_OP_CRC)
            n = 6;
        else if (op != SUBF_OP_HELLO) {
            replyStart(op, SUBF_ERR_OP);
            replyEnd();
            continue;
        }
        for (uint16_t i = 0; i < n; i++)
            b[i] = rxByte();
        rxByte();
        rxByte(); /* a CRC run over its own CRC ends at 0 */
        if (ST.bad || (ST.crc != 0)) {
            replyStart(op, SUBF_ERR_CRC);
            replyEnd();
            continue;
        }

        const uint32_t a = get24(&b[0]);
        if (op == SUBF_OP_HELLO) {
            replyStart(op, SUBF_OK);
            txLong(((uint32_t)'O' << 24) | ((uint32_t)'R' << 16)
                   | ((uint16_t)'T' << 8) | 'X');
            txByte(SUBF_PROTO_VERSION);
            txByte(ST.rxErrors);
        } else if (op == SUBF_OP_PROGRAM) {
            replyStart(op, program(a, &b[3]));
        } else {
            const uint32_t end = get24(&b[3]);
            if ((a >= end) || (end > SUBF_APP_END)) {
                replyStart(op, SUBF_ERR_ADDR);
            } else {
                const uint32_t c = crc32(a, end);
                replyStart(op, SUBF_OK);
                txLong(c);
            }
        }
        replyEnd();
    }
}
