/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * OpenRTX's SUB RAM flasher: one block at 0xFFE0FC, where Icom's loader
 * downloads it, below 0xFFE5FC, where the loader then copies its erase
 * table. No initialised data and no .bss: the state lives at 0xFFE700.
 */
OUTPUT_ARCH(h8300s)
ENTRY(_entry)
MEMORY {
  load (rwx) : ORIGIN = 0xFFE0FC, LENGTH = 0x500
}
SECTIONS {
  .text : {
    KEEP(*(.text.entry))
    *(.text*)
    *(.rodata*)
  } > load
  .data : { *(.data*) *(.bss*) *(COMMON) } > load
  /DISCARD/ : { *(.comment) *(.note*) }
}
/* The SUB's port registers (HM section 10) and the flasher's state */
_PDR1 = 0xFFFFE0;
_PDR2 = 0xFFFFE1;
_PDRB = 0xFFFFEA;
_MSTCR2 = 0xFFFFDD;
_ST = 0xFFE700;
ASSERT(SIZEOF(.data) == 0, "sub_flasher: no initialised or zeroed data")
