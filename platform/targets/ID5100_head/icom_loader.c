/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdint.h>
#include "peripherals/gpio.h"
#include "hwconfig.h"
#include "icom_loader.h"

/*
 * Loader routines, at their addresses in the stock head image (Thumb):
 * the GPIO pull-ups, TIM4, DAC and USART3 (38400 8N1) setup, then the update
 * loop, which never returns. The stock application calls them in this order
 * to hand over to the loader.
 */
#define LOADER_INIT_PULLUPS 0x08001B2D
#define LOADER_INIT_TIM4 0x08001A79
#define LOADER_INIT_DAC 0x08001AE1
#define LOADER_INIT_USART3 0x08001B7F
#define LOADER_UPDATE_LOOP 0x080014FF

extern void Reset_Handler(void) __asm__("_Z13Reset_Handlerv");

void icomLoader_enter()
{
    /*
     * No interrupt may reach OpenRTX handlers once the loader runs: the
     * loader enables interrupts while it sets up its peripherals.
     */
    __disable_irq();
    SysTick->CTRL = 0;
    for (uint8_t i = 0; i < 3; i++) {
        NVIC->ICER[i] = 0xFFFFFFFF;
        NVIC->ICPR[i] = 0xFFFFFFFF;
    }

    /* Loader stack at the top of RAM, privileged thread mode on MSP */
    asm volatile("ldr r0, =0x20014000 \n\t"
                 "msr msp, r0         \n\t"
                 "movs r0, #0         \n\t"
                 "msr control, r0     \n\t"
                 "isb                 \n\t"
                 "ldr r0, =%c0        \n\t"
                 "blx r0              \n\t"
                 "ldr r0, =%c1        \n\t"
                 "blx r0              \n\t"
                 "ldr r0, =%c2        \n\t"
                 "blx r0              \n\t"
                 "ldr r0, =%c3        \n\t"
                 "blx r0              \n\t"
                 "ldr r0, =%c4        \n\t"
                 "blx r0              \n\t"
                 "b .                 \n\t"
                 :
                 : "i"(LOADER_INIT_PULLUPS), "i"(LOADER_INIT_TIM4),
                   "i"(LOADER_INIT_DAC), "i"(LOADER_INIT_USART3),
                   "i"(LOADER_UPDATE_LOOP)
                 : "r0", "memory");

    __builtin_unreachable();
}

#ifdef LOADER_KEY
/**
 * Check whether the recovery key is held, before anything is set up: the
 * loader has already clocked the GPIOs. Active low, sampled over ~10ms.
 */
static int loaderKeyHeld()
{
    for (uint32_t i = 0; i < 20000; i++) {
        if (gpio_readPin(LOADER_KEY) != 0)
            return 0;
    }

    return 1;
}
#endif

/**
 * Application entry, called by the loader with its own stack and clocks.
 */
static void appEntry() __attribute__((noreturn, used));
static void appEntry()
{
#ifdef LOADER_KEY
    if (loaderKeyHeld())
        icomLoader_enter();
#endif

    Reset_Handler();
    __builtin_unreachable();
}

/*
 * Version the loader checks on update: the new image's string (pointer at
 * 0x080BF7F8) must not be older than the installed one (pointer at
 * 0x080BF7F4). Same as stock 1.20, so OpenRTX and stock replace each other.
 */
static const char icomVersion[] = "1.20-000";

const char *const icomLoader_installedVersion
    __attribute__((section(".app_entry.installed_version"), used)) =
        icomVersion;
const char *const icomLoader_imageVersion
    __attribute__((section(".app_entry.image_version"), used)) = icomVersion;

/* Read by the loader at 0x080BF7FC, see linker_script_ID5100_head.ld */
void (*const icomLoader_entry)(void)
    __attribute__((section(".app_entry"), used)) = appEntry;
