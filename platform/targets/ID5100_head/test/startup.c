/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Bare-metal Cortex-M3 startup for lm3s6965evb.
 * Minimal vector table (initial SP + reset handler), .data/.bss init,
 * then jump to main(). -nostdlib, no libc.
 */
#include <stdint.h>

extern int main(void);

/* Symbols from the linker script. */
extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;

void Reset_Handler(void)
{
    /* Copy .data from flash (LMA) to SRAM (VMA). */
    uint32_t *src = &_sidata;
    for (uint32_t *dst = &_sdata; dst < &_edata;)
        *dst++ = *src++;
    /* Zero .bss. */
    for (uint32_t *dst = &_sbss; dst < &_ebss;)
        *dst++ = 0;

    main();

    for (;;) {
    }
}

static void Default_Handler(void)
{
    for (;;) {
    }
}

/* Only the first few vector-table entries matter for this harness. */
__attribute__((section(".isr_vector"),
               used)) void (*const g_vectors[])(void) = {
    (void (*)(void))&_estack, /* 0x00: initial SP */
    Reset_Handler,            /* 0x04: reset */
    Default_Handler,          /* NMI */
    Default_Handler,          /* HardFault */
};
