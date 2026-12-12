/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "stm32f1xx.h"
#include <pthread.h>
#include <errno.h>
#include "adc_stm32.h"

/*
 * STM32F1 ADC driver, single software-triggered conversions. Implements the
 * adc_stm32.h interface shared with the F4 and H7 drivers. The ADC clock
 * prescaler (RCC_CFGR.ADCPRE) is set by SystemInit to stay below 14MHz.
 */

#define ADC_TIMEOUT 100000U

uint16_t adcStm32_sample(const struct Adc *adc, const uint32_t channel);

int adcStm32_init(const struct Adc *adc)
{
    switch ((uint32_t)adc->priv) {
        case ADC1_BASE:
            RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;
            __DSB();
            break;

        default:
            return -EINVAL;
    }

    ADC_TypeDef *pAdc = ((ADC_TypeDef *)adc->priv);

    /* 71.5 cycles sample time on every channel, ~10us per conversion */
    pAdc->SMPR1 = 0x00DB6DB6;
    pAdc->SMPR2 = 0x36DB6DB6;

    /*
     * One conversion per sequence, software trigger (EXTSEL = SWSTART). The
     * first ADON write powers the ADC up, then it needs t_STAB (1us) before
     * the calibration.
     */
    pAdc->SQR1 = 0;
    pAdc->CR1 = 0;
    pAdc->CR2 = ADC_CR2_EXTSEL | ADC_CR2_EXTTRIG | ADC_CR2_ADON;
    for (volatile int i = 0; i < 100; i++)
        ;

    /* Bounded waits: a stuck ADC must not hang the boot */
    pAdc->CR2 |= ADC_CR2_RSTCAL;
    for (uint32_t t = 0; (pAdc->CR2 & ADC_CR2_RSTCAL) && (t < ADC_TIMEOUT); t++)
        ;

    pAdc->CR2 |= ADC_CR2_CAL;
    for (uint32_t t = 0; (pAdc->CR2 & ADC_CR2_CAL) && (t < ADC_TIMEOUT); t++)
        ;

    if (adc->mutex != NULL)
        pthread_mutex_init((pthread_mutex_t *)adc->mutex, NULL);

    return 0;
}

void adcStm32_terminate(const struct Adc *adc)
{
    /* A conversion may be in progress, wait until it finishes */
    if (adc->mutex != NULL)
        pthread_mutex_lock((pthread_mutex_t *)adc->mutex);

    ((ADC_TypeDef *)adc->priv)->CR2 = 0;

    if ((uint32_t)adc->priv == ADC1_BASE) {
        RCC->APB2ENR &= ~RCC_APB2ENR_ADC1EN;
        __DSB();
    }

    if (adc->mutex != NULL)
        pthread_mutex_destroy((pthread_mutex_t *)adc->mutex);
}

uint16_t adcStm32_sample(const struct Adc *adc, const uint32_t channel)
{
    if (channel > 17)
        return 0;

    ADC_TypeDef *pAdc = ((ADC_TypeDef *)adc->priv);

    pAdc->SQR3 = channel;
    pAdc->CR2 |= ADC_CR2_SWSTART;

    for (uint32_t t = 0; ((pAdc->SR & ADC_SR_EOC) == 0) && (t < ADC_TIMEOUT);
         t++)
        ;

    return (uint16_t)pAdc->DR;
}
