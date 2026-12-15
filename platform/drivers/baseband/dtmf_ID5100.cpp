/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "dtmf_ID5100.h"
#include "interfaces/arch_registers.h"

/* The D/A converter, as ctcss_ID5100.cpp drives its channel 0: 10 bits,
 * right-aligned (DADPR.DPSEL = 0) */
#define DA_DADR1 REG16(0x000880C2u)
#define DA_DACR REG8(0x000880C4u)
#define DA_DADPR REG8(0x000880C5u)
#define DACR_DAOE0 0x40u
#define DACR_DAOE1 0x80u
#define DACR_DAE 0x01u
#define MSTPCRA_DA (1u << 19)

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

enum {
    PCLK_HZ = 49152000,
    SAMPLE_HZ = 8000,
    SINE_LEN = 64,
    DA_MID = 512,
    DEFAULT_LEVEL = 255, ///< The whole swing: ~0.95 kHz peak (bench)
    IRQ_PRIO = 5,
};

static const uint16_t ROW_HZ[4] = { 697, 770, 852, 941 };
static const uint16_t COL_HZ[4] = { 1209, 1336, 1477, 1633 };

/* One period of a sine, peak 127 */
static const int8_t SINE[SINE_LEN] = {
    0,    12,   25,   37,   49,   60,   71,   81,   90,   98,   106,
    112,  117,  122,  125,  126,  127,  126,  125,  122,  117,  112,
    106,  98,   90,   81,   71,   60,   49,   37,   25,   12,   0,
    -12,  -25,  -37,  -49,  -60,  -71,  -81,  -90,  -98,  -106, -112,
    -117, -122, -125, -126, -127, -126, -125, -122, -117, -112, -106,
    -98,  -90,  -81,  -71,  -60,  -49,  -37,  -25,  -12,
};

static volatile uint32_t phaseLo, phaseHi;
static volatile uint32_t stepLo, stepHi;
static volatile int16_t level = DEFAULT_LEVEL;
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
    SYSTEM_MSTPCRA &= ~(MSTPCRA_DA | MSTPCRA_TPU0);
    DA_DADPR = 0;
    DA_DACR |= DACR_DAOE1 | DACR_DAE;
    DA_DADR1 = DA_MID;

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

    /* Muted, then back to the input it was before the first tone */
    PORT_DR(PORT_G) &= (uint8_t)~DTMUTE_BIT;
    PORT_DDR(PORT_G) &= (uint8_t)~DTMUTE_BIT;

    DA_DACR &= (uint8_t)~DACR_DAOE1;
    if ((DA_DACR & DACR_DAOE0) == 0)
        DA_DACR &= (uint8_t)~DACR_DAE;
    sending = false;
}

void dtmf_setLevel(uint16_t counts)
{
    level = (int16_t)((counts > 255u) ? 255u : counts);
}

uint32_t dtmf_samples()
{
    return samples;
}

/** TGI2A: one sample of the two tones into the D/A. */
extern "C" __attribute__((interrupt)) void isr_vector_117()
{
    samples++;
    phaseLo += stepLo;
    phaseHi += stepHi;
    int32_t sum = SINE[phaseLo >> 26] + SINE[phaseHi >> 26];
    int32_t v = DA_MID + (sum * level) / 127;
    DA_DADR1 = (uint16_t)v;
}
