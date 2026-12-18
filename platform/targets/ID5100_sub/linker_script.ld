/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 SUB CPU (R4F20102, 96 KB flash, 8 KB RAM): the application area
 * of Icom's boot block. The boot block (0x0000-0x3FFF) is never written.
 * - 0x4000: the application vector table, where 0x17FFC points.
 * - 0x17FF0: the app-valid marker, 0x17FFC its vector table's address.
 * - RAM 0xFFEF68-0xFFEF7F: the DTC register information the boot block's
 *   DTC vector table points to (SCI3_2 RXI and TXI).
 */
OUTPUT_ARCH(h8300s)
ENTRY(_h8s_reset)

MEMORY
{
    app (rx)  : ORIGIN = 0x004000, LENGTH = 0x13FF0
    sig (r)   : ORIGIN = 0x017FF0, LENGTH = 0x10
    ram (rw)  : ORIGIN = 0xFFDF80, LENGTH = 0xFE8
    dtc (rw)  : ORIGIN = 0xFFEF68, LENGTH = 0x18
    stack (rw): ORIGIN = 0xFFEF80, LENGTH = 0x1000
}

SECTIONS
{
    .vectors 0x004000 : { KEEP(*(.vectors)) } > app

    .text : {
        *(.text.startup)
        *(.text*)
        *(.rodata*)
        . = ALIGN(2);
    } > app

    /* Initialised data, copied to RAM at start-up; an empty one is dropped
     * rather than put in the image at its RAM address */
    .data : ALIGN(2) {
        *(.data*)
        . = ALIGN(2);
    } > ram AT > app
    __data_start = ADDR(.data);
    __data_end = ADDR(.data) + SIZEOF(.data);
    __data_load = LOADADDR(.data);

    .bss (NOLOAD) : {
        . = ALIGN(2);
        __bss_start = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(2);
        __bss_end = .;
    } > ram

    .dtc (NOLOAD) : { . += 0x18; } > dtc

    .stack (NOLOAD) : { . += 0x1000; } > stack
    __stack_top = ORIGIN(stack) + LENGTH(stack);

    .signature 0x017FF0 : { KEEP(*(.signature)) } > sig

    /DISCARD/ : { *(.comment) *(.note*) }
}
