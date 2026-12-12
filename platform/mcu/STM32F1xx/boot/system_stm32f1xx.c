/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * CMSIS system file for the STM32F1 connectivity-less devices (F100-F103).
 *
 * SYSCLK = HSE_VALUE * CONFIG_STM32F1_PLL_MUL, AHB = APB1 = APB2 = SYSCLK.
 * The default multiplier of 2 is the clock tree of the stock Icom ID-5100
 * head firmware (9.8304MHz crystal -> 19.6608MHz). The STM32F101 is rated for
 * 36MHz, so the multiplier may go up to 3 with that crystal.
 *
 * If the HSE does not start the system stays on the 8MHz HSI, so that a board
 * with a dead crystal still boots and can be debugged.
 */

#include "stm32f1xx.h"

#ifndef HSE_VALUE
#error "HSE_VALUE must be defined"
#endif

#ifndef CONFIG_STM32F1_PLL_MUL
#define CONFIG_STM32F1_PLL_MUL 2
#endif

#if (CONFIG_STM32F1_PLL_MUL < 2) || (CONFIG_STM32F1_PLL_MUL > 16)
#error "CONFIG_STM32F1_PLL_MUL must be between 2 and 16"
#endif

#define HSI_VALUE 8000000U
#define HSE_STARTUP_TIMEOUT 0x10000U

uint32_t SystemCoreClock = HSI_VALUE;
const uint8_t AHBPrescTable[16] = { 0, 0, 0, 0, 0, 0, 0, 0,
                                    1, 2, 3, 4, 6, 7, 8, 9 };
const uint8_t APBPrescTable[8] = { 0, 0, 0, 0, 1, 2, 3, 4 };

void SystemInit(void)
{
    /*
     * Back to the reset clock configuration, in case a loader ran before us:
     * the PLL can only be stopped once the HSI is the system clock again.
     */
    RCC->CR |= RCC_CR_HSION;
    for (uint32_t t = 0; ((RCC->CR & RCC_CR_HSIRDY) == 0) && (t < 0x10000); t++)
        ;

    RCC->CFGR = 0;
    for (uint32_t t = 0;
         ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) && (t < 0x10000); t++)
        ;

    RCC->CR &= ~(RCC_CR_HSEON | RCC_CR_CSSON | RCC_CR_PLLON);
    RCC->CR &= ~RCC_CR_HSEBYP;
    RCC->CIR = 0x009F0000;

    RCC->CR |= RCC_CR_HSEON;
    uint32_t timeout = HSE_STARTUP_TIMEOUT;
    while (((RCC->CR & RCC_CR_HSERDY) == 0) && (timeout > 0))
        timeout--;

    if ((RCC->CR & RCC_CR_HSERDY) == 0) {
        RCC->CR &= ~RCC_CR_HSEON;
        SystemCoreClockUpdate();
        return;
    }

    /*
     * Prefetch on, and the fewest flash wait states for the clock: none up to
     * 24MHz, one to 48MHz, two above (RM0008 Rev 21, 3.3.3, FLASH_ACR
     * LATENCY, p. 60). The stock ID-5100 head sets two at 19.66MHz, which
     * runs code from flash at a third of the speed between prefetches.
     */
    uint32_t sysclk = HSE_VALUE * CONFIG_STM32F1_PLL_MUL;
    uint32_t latency = FLASH_ACR_LATENCY_1;
    if (sysclk <= 24000000U)
        latency = 0;
    else if (sysclk <= 48000000U)
        latency = FLASH_ACR_LATENCY_0;
    FLASH->ACR = FLASH_ACR_PRFTBE | latency;

    /* ADC clock must stay below 14MHz */
    uint32_t adcpre = RCC_CFGR_ADCPRE_DIV2;
    if (sysclk / 2 > 14000000U)
        adcpre = RCC_CFGR_ADCPRE_DIV4;

    RCC->CFGR = RCC_CFGR_PLLSRC
              | ((CONFIG_STM32F1_PLL_MUL - 2) << RCC_CFGR_PLLMULL_Pos)
              | RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE1_DIV1 | RCC_CFGR_PPRE2_DIV1
              | adcpre;

    RCC->CR |= RCC_CR_PLLON;
    while ((RCC->CR & RCC_CR_PLLRDY) == 0)
        ;

    RCC->CFGR |= RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL)
        ;

    SystemCoreClockUpdate();
}

void SystemCoreClockUpdate(void)
{
    uint32_t cfgr = RCC->CFGR;
    uint32_t sysclk;

    switch (cfgr & RCC_CFGR_SWS) {
        case RCC_CFGR_SWS_HSE:
            sysclk = HSE_VALUE;
            break;

        case RCC_CFGR_SWS_PLL: {
            uint32_t mul = ((cfgr & RCC_CFGR_PLLMULL) >> RCC_CFGR_PLLMULL_Pos);
            mul = (mul >= 14) ? 16 : (mul + 2);

            uint32_t src = HSI_VALUE / 2;
            if (cfgr & RCC_CFGR_PLLSRC) {
                src = HSE_VALUE;
                if (cfgr & RCC_CFGR_PLLXTPRE)
                    src /= 2;
            }

            sysclk = src * mul;
            break;
        }

        default:
            sysclk = HSI_VALUE;
            break;
    }

    SystemCoreClock = sysclk >> AHBPrescTable[(cfgr & RCC_CFGR_HPRE) >> 4];
}
