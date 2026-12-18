/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID-5100 MAIN (RX610 R5F56106) app under the stock Icom boot block.
 *
 * App flash: 0xFFF00000-0xFFFFBFFF (1008 KB, the blocks the stock loader
 * erases). 0xFFFFC000-0xFFFFFFFF is the boot block and is never emitted.
 * RAM: 128 KB on-chip at 0x0; the 512 KB CS1 SRAM at 0x07000000 is left to
 * the bus setup in C (unused by the FM radio side).
 */
OUTPUT_ARCH(rx)
ENTRY(_PowerON_Reset)

/* Interrupt stack (ISP): the tick and yield handlers run the scheduler on it. */
__istack_size = DEFINED(__istack_size) ? __istack_size : 0x800;

MEMORY
{
  RAM      (rwx) : ORIGIN = 0x00000000, LENGTH = 0x00020000
  APP      (rx)  : ORIGIN = 0xFFF00000, LENGTH = 0x000FBFE8
  CONTRACT (r)   : ORIGIN = 0xFFFFBFE8, LENGTH = 0x18
}

SECTIONS
{
  .rvectors 0xFFF00000 : { KEEP(*(.rvectors)) } > APP
  ASSERT(SIZEOF(.rvectors) == 0x400, "interrupt table must be 256 words")

  .appfvectors 0xFFF00400 : { KEEP(*(.appfvectors)) } > APP
  ASSERT(SIZEOF(.appfvectors) == 0x80, "app fixed table must be 32 words")

  .version 0xFFF00480 : { KEEP(*(.version)) } > APP

  .text 0xFFF00500 :
  {
    *(.text P .text.* P.* .stub .gnu.linkonce.t.*)
    KEEP(*(.init)) KEEP(*(.fini))
    . = ALIGN(4);
  } > APP

  .rodata : ALIGN(4)
  {
    *(.rodata C C_1 C_2 W W_1 W_2 .rodata.* .gnu.linkonce.r.* .rodata1)
    *(.eh_frame_hdr) KEEP(*(.eh_frame))
    KEEP(*(.gcc_except_table)) *(.gcc_except_table.*)
    . = ALIGN(4);
  } > APP

  /* Constructor tables, walked by Miosix (stage_2_boot.cpp). */
  .init_array : ALIGN(4)
  {
    __miosix_init_array_start = .;
    KEEP(*(SORT(.miosix_init_array.*)))
    KEEP(*(.miosix_init_array))
    __miosix_init_array_end = .;
    __preinit_array_start = .;
    KEEP(*(.preinit_array))
    __preinit_array_end = .;
    __init_array_start = .;
    KEEP(*(SORT(.init_array.*)))
    KEEP(*(.init_array))
    __init_array_end = .;
    _ctor_start = .;
    KEEP(*(SORT(.ctors.*)))
    KEEP(*(.ctors))
    _ctor_end = .;
    KEEP(*(.fini_array*)) KEEP(*(.dtors))
  } > APP

  .data : ALIGN(4)
  {
    __data_start = .;
    *(.data D D_1 D_2 .data.* .gnu.linkonce.d.* .sdata .sdata.* .data1)
    . = ALIGN(4);
    __data_end = .;
  } > RAM AT > APP
  __data_load = LOADADDR(.data);
  __data_size = __data_end - __data_start;
  __app_end = __data_load + __data_size;

  ASSERT(__app_end <= 0xFFFFBFE8, "app image runs into the boot-block contract words")

  .contract 0xFFFFBFE8 : { KEEP(*(.contract)) } > CONTRACT
  ASSERT(ADDR(.contract) + SIZEOF(.contract) <= 0xFFFFC000,
         "nothing may be placed in the Icom boot block (0xFFFFC000+)")

  .bss (NOLOAD) : ALIGN(4)
  {
    __bss_start = .;
    *(.bss B B_1 B_2 .bss.* .sbss .sbss.* .gnu.linkonce.b.* COMMON)
    . = ALIGN(4);
    __bss_end = .;
  } > RAM
  __bss_size = __bss_end - __bss_start;

  .noinit (NOLOAD) : ALIGN(4)
  {
    *(.noinit .noinit.*)
    . = ALIGN(4);
    _end = .;
    PROVIDE(end = .);
  } > RAM

  /* [ .data .bss | heap (thread stacks, malloc) ... | ISP ] 0x20000.
   * Before the first thread runs, the top of the heap is the boot stack. */
  __istack_top = ORIGIN(RAM) + LENGTH(RAM);
  _heap_end    = __istack_top - __istack_size;
  ASSERT(_end + 0x1000 <= _heap_end, "RAM overflow: no room left for the heap")

  /* The static RAM budget. Codec 2's M17 decoder takes about 49 KB of the
   * heap when a call starts (its 16 KB thread, its state, the speaker
   * stream). On the bench (65a4a1366, data + bss about 39.7 KB) 8,368 B of
   * heap stayed free while it decoded, and static RAM and heap trade one
   * for one: at 40 KB the decoder keeps about 8 KB spare for a prompt or a
   * DSP route. A few KB more of static RAM has silently stopped Codec 2's
   * start three times (the SUB traces, the DMR dump ring, c2bench): take
   * buffers from the heap while they are used instead of raising this. */
  __static_ram_budget = DEFINED(__static_ram_budget) ? __static_ram_budget : 40960;
  ASSERT(_end - ORIGIN(RAM) <= __static_ram_budget,
         "static RAM over budget: Codec 2's M17 decoder would not start (linker_script.ld)")

  .comment 0 : { *(.comment) }
  .debug_info 0 : { *(.debug_info .gnu.linkonce.wi.*) }
  .debug_abbrev 0 : { *(.debug_abbrev) }
  .debug_line 0 : { *(.debug_line .debug_line.* .debug_line_end) }
  .debug_frame 0 : { *(.debug_frame) }
  .debug_str 0 : { *(.debug_str) }
  .debug_line_str 0 : { *(.debug_line_str) }
  .debug_loc 0 : { *(.debug_loc) }
  .debug_loclists 0 : { *(.debug_loclists) }
  .debug_rnglists 0 : { *(.debug_rnglists) }
  .debug_aranges 0 : { *(.debug_aranges) }
  .debug_ranges 0 : { *(.debug_ranges) }
  .debug_macro 0 : { *(.debug_macro) }
  /DISCARD/ : { *(.note.GNU-stack) *(.gnu_debuglink) }
}
