/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "ctcss_ID5100.h"
#include "core/ctcssDetector.hpp"
#include "adc_rx610.h"
#include "interfaces/arch_registers.h"

/*
 * The D/A converter: DA0 (P66) is the DTCS net's drive, summed through
 * an RC ladder into the SC-1445's OP2. Ten bits, right-aligned in the
 * 16-bit register with DADPR.DPSEL = 0 (bench readback: 0x8000 written
 * reads 0x0000), so the table's 10-bit values go in as they are.
 */
#define DA_DADR0 REG16(0x000880C0u)
#define DA_DADR1 REG16(0x000880C2u)
#define DA_DACR REG8(0x000880C4u)
#define DA_DADPR REG8(0x000880C5u)
#define DACR_DAOE0 0x40u
#define DACR_DAOE1 0x80u
#define DACR_DAE 0x01u

/* The TPU channels: TPU0 steps the tone table, TPU1 samples the
 * receiver's tone line at 2 kHz. Register offsets per the TPU chapter;
 * both count PCLK/1 and clear on their TGRA compare match (TCR 0x20). */
#define TPU_TCR(ch) REG8(0x00088110u + (ch) * 0x10u)
#define TPU_TMDR(ch) REG8(0x00088111u + (ch) * 0x10u)
#define TPU_TIOR(ch) REG8(0x00088112u + (ch) * 0x10u)
#define TPU_TIER(ch) REG8(0x00088114u + (ch) * 0x10u)
#define TPU_TCNT(ch) REG16(0x00088116u + (ch) * 0x10u)
#define TPU_TGRA(ch) REG16(0x00088118u + (ch) * 0x10u)
#define TPU_TSTR REG8(0x00088100u)

constexpr uint32_t PCLK_HZ = 49152000;

/* One period of the tone, 16 steps. A quarter of full scale: the RC
 * ladder into the modulator attenuates, and CTCSS wants ~0.75 kHz of
 * the 5 kHz deviation, not the whole swing -- the bench tunes this. */
static const uint16_t TONE_SINE[16] = {
    512, 713, 896, 1042, 1136, 1168, 1136, 1042,
    896, 713, 512, 311,  128,  0,    0,    0,
};

/* The receive detector: coefficients for 2 kHz, a 250 ms window (the
 * CS7000's parameters), and the 2 kHz sampler's period. */
constexpr uint32_t RX_SAMPLE_HZ = 2000;
static CtcssDetector ctcss(ctcssCoeffs2k, RX_SAMPLE_HZ / 4, 20.0f);

static volatile uint8_t toneIdx;
static volatile bool toneOn;

/* The sampler's ring: the ISR fills, the poll drains. Two samples of
 * slack for the 10 ms poll and the ISR racing. */
#define RX_RING 64
static volatile int16_t rxRing[RX_RING];
static volatile uint8_t rxWr;
static uint8_t rxRd;

/* The fifty CTCSS tones in deci-Hz, the same values as the shared
 * ctcss_tone table in core/cps.c (which the main's build does not
 * compile -- the head picks a tone's index into this list and sends the
 * deci-Hz over the link, so the two tables only need to agree). */
static const uint16_t CTCSS_TONES[50] = {
    670,  693,  719,  744,  770,  797,  825,  854,  885,  915,
    948,  974,  1000, 1035, 1072, 1109, 1148, 1188, 1230, 1273,
    1318, 1365, 1413, 1462, 1514, 1567, 1598, 1622, 1655, 1679,
    1713, 1738, 1773, 1799, 1835, 1862, 1899, 1928, 1966, 1995,
    2035, 2065, 2107, 2181, 2257, 2291, 2336, 2418, 2503, 2541,
};

/* The tone frequency's index; -1 when the configured value is not one
 * of the fifty. */
static int ctcssIndex(uint16_t deciHz)
{
    for (uint8_t i = 0; i < 50; i++)
        if (CTCSS_TONES[i] == deciHz)
            return i;
    return -1;
}

uint16_t ctcss_toneAt(uint8_t idx)
{
    return (idx < 50) ? CTCSS_TONES[idx] : 0;
}

void ctcss_txStart(uint16_t deciHz)
{
    uint32_t hz = deciHz / 10;
    if (hz == 0)
        return;
    toneIdx = 0;
    toneOn = true;
    /* The D/A starts in module stop (MSTPCRA bit 19): release it before
     * any register write, as the mic's decoder does for the TPU. */
    SYSTEM_MSTPCRA &= ~(1u << 19);
    DA_DADPR = 0; /* the data right-aligned */
    DA_DACR |= DACR_DAOE0 | DACR_DAE;
    DA_DADR0 = TONE_SINE[0];
    TPU_TGRA(0) = static_cast<uint16_t>(PCLK_HZ / (16 * hz));
    TPU_TCNT(0) = 0;
    TPU_TCR(0) = 0x20;  /* PCLK/1, clear on TGRA compare match */
    TPU_TIER(0) = 0x01; /* TGIEA */
    ICU_IPR(0x4C) = 5;  /* TGI0A's group, as the mic's decoder sets its */
    ICU_IER(104) |= 0x01u;
    TPU_TSTR |= 0x01u;
}

void ctcss_txStop()
{
    toneOn = false;
    TPU_TSTR &= (uint8_t)~0x01u;
    TPU_TIER(0) = 0;
    ICU_IER(104) &= (uint8_t)~0x01u;
    DA_DACR &= (uint8_t)~DACR_DAOE0;
    if ((DA_DACR & DACR_DAOE1) == 0) // DTMF may still be sending on DA1
        DA_DACR &= (uint8_t)~DACR_DAE;
}

void ctcss_rxStart()
{
    rxWr = 0;
    rxRd = 0;
    ctcss.reset();
    TPU_TGRA(1) = static_cast<uint16_t>(PCLK_HZ / RX_SAMPLE_HZ);
    TPU_TCNT(1) = 0;
    TPU_TCR(1) = 0x20;
    TPU_TIER(1) = 0x01;
    ICU_IPR(0x4E) = 5;
    ICU_IER(111) |= 0x80u;
    TPU_TSTR |= 0x02u;
}

void ctcss_rxStop()
{
    TPU_TSTR &= (uint8_t)~0x02u;
    TPU_TIER(1) = 0;
    ICU_IER(111) &= (uint8_t)~0x80u;
}

bool ctcss_rxTone(uint16_t deciHz)
{
    int idx = ctcssIndex(deciHz);
    if (idx < 0)
        return false;

    /* Drain whatever the sampler took since the last poll. The ring is
     * one byte behind and ahead of the writer, so an ISR landing mid-run
     * costs at most a torn sample slot -- the detector tolerates it. */
    int16_t buf[RX_RING];
    size_t n = 0;
    while (rxRd != rxWr && n < RX_RING - 1) {
        buf[n++] = rxRing[rxRd];
        rxRd = (uint8_t)((rxRd + 1) % RX_RING);
    }
    if (n > 0)
        ctcss.update(buf, n);

    return ctcss.toneDetected(static_cast<uint8_t>(idx));
}

/* The vector table names the handlers in C: as C++ functions they were
 * never linked, and neither the tone nor the sampler ever ran. */

/** TGI0A: step the tone table into the D/A. */
extern "C" __attribute__((interrupt)) void isr_vector_104()
{
    if (toneOn) {
        toneIdx = (uint8_t)((toneIdx + 1) & 0x0F);
        DA_DADR0 = TONE_SINE[toneIdx];
    }
}

/** TGI1A: take one sample of the receiver's tone line. */
extern "C" __attribute__((interrupt)) void isr_vector_111()
{
    /* AN12, the discriminator's tone-filter output: 10-bit unsigned,
     * centered for the detector. */
    rxRing[rxWr] = static_cast<int16_t>(adc_rx610_read(12)) - 512;
    rxWr = (uint8_t)((rxWr + 1) % RX_RING);
}
