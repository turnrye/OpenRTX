/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "dtmf_ID5100.h"
#include "dac_rx610.h"
#include "toneSine_ID5100.h"
#include "interfaces/arch_registers.h"

/* TPU2, unit 0: the registers follow TPU0's at 0x10 per channel. Its
 * TGI2A is vector 117 in IPR group 0x50 (RX610/RX630 differences
 * application note R01AN1080EJ0100, table 2.10, the RX610 vector table) */
#define TPU2_TCR REG8(0x00088130u)
#define TPU2_TIER REG8(0x00088134u)
#define TPU2_TCNT REG16(0x00088136u)
#define TPU2_TGRA REG16(0x00088138u)
#define TPU_TSTR REG8(0x00088100u)
#define TSTR_CST2 0x04u
#define TGI2A_VECTOR 117u
#define TGI2A_IPR 0x50u
#define MSTPCRA_TPU0 (1u << 13)

/* DTMUTE, PG3: low mutes the DTMF/beep net (rx610-radio-control.md) */
#define PORT_G 16u
#define DTMUTE_BIT 0x08u

/* Stock sums its two tones at 32,336.8 Hz (tone-encode.md 5.1); 32 kHz
 * divides PCLK exactly */
enum {
    PCLK_HZ = 49152000,
    SAMPLE_HZ = 32000,
    DEFAULT_LEVEL = 142, ///< The cal byte of the bench radio
    IRQ_PRIO = 5,
};

static const uint16_t ROW_HZ[4] = { 697, 770, 852, 941 };
static const uint16_t COL_HZ[4] = { 1209, 1336, 1477, 1633 };

static volatile uint32_t phaseLo, phaseHi;
static volatile uint32_t stepLo, stepHi;
static volatile uint8_t level = DEFAULT_LEVEL;
static volatile uint32_t samples;
static bool sending;

/** The phase step of a tone, in 2^32 per sample. */
static uint32_t phaseStep(uint16_t hz)
{
    return (uint32_t)(((uint64_t)hz << 32) / SAMPLE_HZ);
}

void dtmf_start(uint8_t row, uint8_t col)
{
    stepLo = phaseStep(ROW_HZ[row & 3u]);
    stepHi = phaseStep(COL_HZ[col & 3u]);
    if (sending)
        return;

    phaseLo = 0;
    phaseHi = 0;
    SYSTEM_MSTPCRA &= ~MSTPCRA_TPU0;

    PORT_DR(PORT_G) |= DTMUTE_BIT;
    PORT_DDR(PORT_G) |= DTMUTE_BIT;

    TPU2_TGRA = (uint16_t)(PCLK_HZ / SAMPLE_HZ);
    TPU2_TCNT = 0;
    TPU2_TCR = 0x20;  /* PCLK/1, clear on TGRA compare match */
    TPU2_TIER = 0x01; /* TGIEA */
    ICU_IPR(TGI2A_IPR) = IRQ_PRIO;
    ICU_IER(TGI2A_VECTOR) |= ICU_IER_BIT(TGI2A_VECTOR);
    TPU_TSTR |= TSTR_CST2;
    sending = true;
}

void dtmf_stop()
{
    if (!sending)
        return;

    TPU_TSTR &= (uint8_t)~TSTR_CST2;
    TPU2_TIER = 0;
    ICU_IER(TGI2A_VECTOR) &= (uint8_t)~ICU_IER_BIT(TGI2A_VECTOR);
    dacRx610_write(1, DAC_RX610_MID);

    /* Muted, as stock leaves it outside DTMF */
    PORT_DR(PORT_G) &= (uint8_t)~DTMUTE_BIT;
    sending = false;
}

void dtmf_setLevel(uint8_t calLevel)
{
    level = calLevel;
}

uint32_t dtmf_samples()
{
    return samples;
}

/** TGI2A: one sample of the two tones into DA1, each scaled as stock
 *  scales its two tables, 0x100 + (sin * A >> 9) */
extern "C" __attribute__((interrupt)) void isr_vector_117()
{
    samples++;
    phaseLo += stepLo;
    phaseHi += stepHi;
    const int32_t lo = (toneSine[phaseLo >> 26] * level) >> 9;
    const int32_t hi = (toneSine[phaseHi >> 26] * level) >> 9;
    dacRx610_write(1, (uint16_t)(DAC_RX610_MID + lo + hi));
}
