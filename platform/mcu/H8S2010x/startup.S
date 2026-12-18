/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * H8S/20103 group, application in a boot block's app area: the boot block
 * owns the hardware vectors and calls each application vector with
 * jsr @(4n, @app_table) from a trampoline that saved ER0-ER1 and ends in
 * rte. So a handler here is a subroutine: it saves what C may clobber
 * besides ER0-ER1 (ER2-ER3) and returns with rts.
 */
    .h8300s
    .section .text.startup,"ax"
    .global _h8s_reset
_h8s_reset:
    mov.l   #__stack_top,er7
    orc     #0x80,ccr
    /* A recovery escape, before anything touches memory: may not return */
    jsr     @_h8s_earlyEscape

    /* .data from flash, .bss zeroed */
    mov.l   #__data_load,er0
    mov.l   #__data_start,er1
    mov.l   #__data_end,er2
1:  cmp.l   er2,er1
    bhs     2f
    mov.b   @er0+,r3l
    mov.b   r3l,@er1
    inc.l   #1,er1
    bra     1b
2:  mov.l   #__bss_start,er1
    mov.l   #__bss_end,er2
    sub.b   r3l,r3l
3:  cmp.l   er2,er1
    bhs     4f
    mov.b   r3l,@er1
    inc.l   #1,er1
    bra     3b
4:  jsr     @_main
5:  bra     5b

/* Interrupt entries, one per C handler */
    .macro  ISR name, handler
    .global \name
\name:
    stm.l   er2-er3,@-er7
    jsr     @\handler
    ldm.l   @er7+,er2-er3
    rts
    .endm

    ISR     _h8s_isrIrq1, _h8s_irq1
    ISR     _h8s_isrSciRx, _h8s_sciRx
    ISR     _h8s_isrSciTx, _h8s_sciTx
    ISR     _h8s_isrTrc, _h8s_trc

    .global _h8s_isrDefault
_h8s_isrDefault:
    rts

/* Jump to an absolute address with a fresh stack: the boot block's loader */
    .global _h8s_jump
_h8s_jump:
    orc     #0x80,ccr
    mov.l   #__stack_top,er7
    jmp     @er0
