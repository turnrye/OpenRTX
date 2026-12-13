/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 MAIN (RX610) startup for an app under the stock Icom boot block.
 *
 * The boot block (0xFFFFC000-0xFFFFFFFF) is never touched. It owns the
 * hardware reset vector and, when "Icom Inc\0" is at 0xFFFFBFF0, jumps to
 * word 31 of the table that 0xFFFFBFE8 points to. The app mirrors the stock
 * layout:
 *   0xFFF00000  256-word interrupt table (INTB is set to it directly)
 *   0xFFF00400  32-word app fixed table (exceptions 20..30, reset 31)
 *   0xFFF00480  version strings read by the boot block's downgrade check
 *   0xFFFFBFE8  contract: fixed-table ptr, IRQ-table ptr, "Icom Inc\0"
 *
 * Tables and strings live in "a" sections: GNU ld word-swaps code sections
 * in a big-endian link but not data, so a .long in .text would read back
 * byte-reversed.
 */

#define BOOT_LOADER_ENTRY 0xFFFFC650   /* boot-block loader branch        */
#define RECOVERY_MAGIC    0x4C4F4144   /* "LOAD": app asked for the loader */

/* [DATA] break: PC6 = RxD5 = RX232, the MAX3221 (IC318) output. It runs from
 * 3VS, which PCON (P55) switches, and inverts: RS-232 idle (or an open jack)
 * reads 1, a break (TX at space) reads 0. A poll is 4 instructions, so at
 * least 4 ICLK (49.152 MHz), more with the I/O read: BREAK_MIN >= 200 ms,
 * BREAK_WAIT >= 120 s.                                                     */
#define P1_PORT    0x0008C041          /* bit 1: PDV, 1 = supply OK        */
#define P5_DDR     0x0008C005          /* bit 5: PCON; P5.DR at +0x20      */
#define PC_PORT    0x0008C04C          /* bit 6: RxD5                      */
#define BREAK_MIN  2457600             /* polls low before it counts       */
#define BREAK_WAIT 1474560000          /* polls waiting for the release    */

/* Recovery runs before any of our code, so it must not depend on it. Two waits
 * make that true on a cold power-up, where the CPU comes out of reset before
 * the supply says it is good and before the RS-232 receiver has power:
 *
 *  - PDV (IC324, 4.2 V detector) rises later than RES# (IC308, on CPU3.3V)
 *    releases, so a plain "PDV low means supply failing" test skipped the break
 *    check on every cold start and locked the diagnostic image out.
 *  - 3VS, and with it the MAX3221, takes a few ms to rise after PCON goes high,
 *    so the first PC6 sample was meaningless.
 *
 * PDV_WAIT is at least 100 ms (4 ICLK a poll, plus the I/O read). RAIL_SETTLE
 * is 50-100 ms (a 2-instruction loop at 2-4 ICLK), far more than 3VS and the
 * MAX3221's charge pump need. The PDV wait is deliberately short: on a cold start PDV follows the supply within
 * milliseconds, so the wait usually ends at once, while after a supply failure
 * (PDV low and staying low) the CPU must not spin on the super-cap, which is
 * what carries it into standby. */
#define PDV_WAIT   1228800             /* ~100 ms for PDV to rise          */
#define RAIL_SETTLE 1228800            /* loops for 3VS after PCON on      */

/* ---------------------------------------------------------------------- */
/* Interrupt table (INTB), 256 weak entries: define isr_vector_N in C.    */
/* ---------------------------------------------------------------------- */
	.macro	rvec n
	.weak	_isr_vector_\n
	.set	_isr_vector_\n, _isr_default
	.long	_isr_vector_\n
	.endm

	.section .rvectors, "a"
	.p2align 2
	.global	__rvectors
__rvectors:
	.altmacro
	.set	vecno, 0
	.rept	256
	rvec	%vecno
	.set	vecno, vecno + 1
	.endr
	.noaltmacro

/* ---------------------------------------------------------------------- */
/* App fixed table: same indices as 0xFFFFFF80. The boot block's exception */
/* trampolines JSR to words 20..30, its reset code JMPs to word 31.        */
/* ---------------------------------------------------------------------- */
	.section .appfvectors, "a"
	.p2align 2
	.global	__appfvectors
__appfvectors:
	.rept	20
	.long	0xFFFFFFFF
	.endr
	.long	_exc_privileged		/* 20: privileged instruction */
	.long	_exc_reserved		/* 21 */
	.long	_exc_reserved		/* 22 */
	.long	_exc_undefined		/* 23: undefined instruction */
	.long	_exc_reserved		/* 24 */
	.long	_exc_fpu		/* 25: floating point */
	.long	_exc_reserved		/* 26 */
	.long	_exc_reserved		/* 27 */
	.long	_exc_reserved		/* 28 */
	.long	_exc_reserved		/* 29 */
	.long	_exc_nmi		/* 30: NMI */
	.long	_PowerON_Reset		/* 31: reset entry */

/* ---------------------------------------------------------------------- */
/* Version strings at 0xFFF00480 / 0xFFF00489, as in stock 1.21 (e7). The */
/* loader refuses an image whose 0x480 string is older than the installed  */
/* 0x489 one, and non-digit text parses as 0: these let OpenRTX go on over */
/* stock and stock (e7) go back on over OpenRTX.                           */
/* ---------------------------------------------------------------------- */
	.section .version, "a"
	.ascii	"1.21-E00\0"		/* 0xFFF00480: this image */
	.ascii	"1.20-000\0"		/* 0xFFF00489: "installed", for the next update */

/* ---------------------------------------------------------------------- */
/* Boot-block contract at 0xFFFFBFE8.                                     */
/* ---------------------------------------------------------------------- */
	.section .contract, "a"
	.long	__appfvectors		/* 0xFFFFBFE8 */
	.long	__rvectors		/* 0xFFFFBFEC */
	.ascii	"Icom Inc\0"		/* 0xFFFFBFF0: app-valid signature */

/* Survives reset: not in .bss, so the startup can read it before zeroing. */
	.section .noinit, "aw", @nobits
	.p2align 2
	.global	_recovery_request
_recovery_request:
	.space	4

/* ---------------------------------------------------------------------- */
/* Reset entry, reached by JMP from the boot block (ISP, SCKCR already set */
/* and every module stopped). Miosix stage 1: interrupts off, USP = top of */
/* the heap as a boot stack (abandoned once the first thread runs, as on  */
/* Cortex-M), .data/.bss set up, then _init() starts the kernel.          */
/* ---------------------------------------------------------------------- */
	.text
	.global	_PowerON_Reset
_PowerON_Reset:
	clrpsw	i
	mvtc	#__istack_top, isp
	mvtc	#_heap_end, usp
	mvtc	#__rvectors, intb
	mvtc	#0x100, fpsw		/* DN=1, as after reset */

	/* Recovery: the app asked for the stock loader before resetting. */
	mov.l	#_recovery_request, r1
	mov.l	[r1], r2
	cmp	#RECOVERY_MAGIC, r2
	bne	1f
	mov.l	#0, r2
	mov.l	r2, [r1]
	bra	9f
1:
	/* Recovery from the PC, before any of our code can hang: [DATA] held
	 * in break from reset for BREAK_MIN polls, then let go.
	 *
	 * Wait for PDV rather than treating it as "supply failing": at a cold
	 * power-up RES# releases first and PDV follows, and skipping the check
	 * then is what locks a build out. Bounded, so a real supply failure
	 * still reaches the application as before. */
	mov.l	#P1_PORT, r1
	mov.l	#PDV_WAIT, r3
8:	btst	#1, [r1].b
	bne	12f			/* supply OK: carry on */
	sub	#1, r3
	bne	8b
	bra	10f			/* still failing: the loader would stall */
12:
	/* PCON on, then let 3VS rise before trusting the receiver's output. */
	mov.l	#P5_DDR, r1
	bset	#5, 0x20[r1].b
	bset	#5, [r1].b
	mov.l	#RAIL_SETTLE, r3
13:	sub	#1, r3
	bne	13b
	/* The break must read low on every sample of the window. Any high
	 * sample means no break: boot the application. Deciding on a single
	 * low sample instead would send a radio to the loader on one glitch
	 * at power-up; the rail settle above is what keeps an early high
	 * reading from cutting a real break short. */
	mov.l	#PC_PORT, r2
	mov.l	#BREAK_MIN, r3
6:	btst	#6, [r2].b
	bne	11f			/* idle (or released): no break, boot */
	sub	#1, r3
	bne	6b
	mov.l	#BREAK_WAIT, r3
7:	btst	#6, [r2].b
	bne	9f			/* released: loader, SCI5 sees no break */
	sub	#1, r3
	bne	7b
11:	bclr	#5, 0x20[r1].b		/* PCON off again, as after reset */
	bclr	#5, [r1].b
	bra	10f
9:	mov.l	#BOOT_LOADER_ENTRY, r1
	jmp	r1
10:
	/* Copy .data from its flash load image to RAM. */
	mov.l	#__data_start, r1
	mov.l	#__data_load, r2
	mov.l	#__data_size, r3
	cmp	#0, r3
	beq	3f
2:	mov.b	[r2+], r4
	mov.b	r4, [r1+]
	sub	#1, r3
	bne	2b
3:
	/* Zero .bss. */
	mov.l	#__bss_start, r1
	mov.l	#0, r2
	mov.l	#__bss_size, r3
	cmp	#0, r3
	beq	5f
4:	mov.b	r2, [r1+]
	sub	#1, r3
	bne	4b
5:
	/* Miosix stage 2 (kernel/stage_2_boot.cpp) on the user stack. */
	setpsw	u
	bsr.a	__init
8:	bra	8b

	.global	_isr_default
_isr_default:
	bra	_isr_default

	.weak	_exc_privileged, _exc_undefined, _exc_fpu, _exc_nmi, _exc_reserved
_exc_privileged:
_exc_undefined:
_exc_fpu:
_exc_nmi:
_exc_reserved:
	bra	_exc_reserved
