/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/delays.h"
#include "core/utils.h"
#include <errno.h>
#include "drivers/baseband/AK2365A.h"

static inline void writeReg(const struct ak2365a *dev, uint8_t reg, uint8_t value)
{
    uint8_t data[2];

    data[0] = (reg & 0x3f) << 1;
    data[1] = value;

    gpioPin_clear(&dev->cs);
    spi_send(dev->spi, &data, 2);
    gpioPin_set(&dev->cs);
}


void AK2365A_init(const struct ak2365a *dev)
{
    gpioPin_setMode(&dev->cs, OUTPUT);
    gpioPin_setMode(&dev->res, OUTPUT);

    gpioPin_clear(&dev->res);
    gpioPin_set(&dev->cs);

    delayUs(100);
    gpioPin_set(&dev->res);

    writeReg(dev, 0x04, 0xAA);   // Software reset
    writeReg(dev, 0x01, 0xC1);   // Operating mode 6, LO freq 50.4MHz
    writeReg(dev, 0x02, 0x33);   // Enable calibration
    writeReg(dev, 0x03, 0x00);   // IF buffer gain 5dB
    writeReg(dev, 0x0B, 0x01);   // AGC auto, AGC1 gain 21dB
    writeReg(dev, 0x0C, 0x80);   // AGC2 gain 12dB
}

void AK2365A_terminate(const struct ak2365a *dev)
{
    gpioPin_clear(&dev->res);
}

/**
 * Value of register 0x01 in operation: mode 7, local oscillator at 50.4MHz.
 * The values of BS and LOFREQ are those the driver always wrote.
 */
static uint8_t controlReg1(const uint8_t bw, const enum AK2365A_BAND band)
{
    uint8_t reg01 = AK2365A_REG01_BS(7) | AK2365A_REG01_BPF_BW(bw)
                  | AK2365A_REG01_LOFREQ(1);
    if(band == AK2365A_BAND_WIDE)
        reg01 |= AK2365A_REG01_BAND;

    return reg01;
}

void AK2365A_setDemodLevel(const struct ak2365a *dev, const uint8_t bw,
                           const enum AK2365A_BAND band)
{
    writeReg(dev, 0x01, controlReg1(bw, band));
}

void AK2365A_setFilterBandwidth(const struct ak2365a *dev, const uint8_t bw)
{
    // BPF_BW[1:0] in register 0x01, BPF_BW[2] (F0 select) in register 0x0B.
    uint8_t reg01 = controlReg1(bw, AK2365A_BAND_NARROW);
    uint8_t reg0B = 0x01 | ((bw & 0x04) << 5);

    writeReg(dev, 0x01, reg01);  // Operating mode 7, LO freq. 50.4MHz
    delayMs(1);
    writeReg(dev, 0x01, reg01);  // Operating mode 7, LO freq. 50.4MHz
    writeReg(dev, 0x02, 0x1E);   // AGC time = 3, AGC step 2dB
    writeReg(dev, 0x03, 0x00);   // IF buffer gain 5dB
    writeReg(dev, 0x0B, reg0B);  // BPF_BW[2], AGC auto
    writeReg(dev, 0x0C, 0x80);   // AGC2 gain 12dB
}

int AK2365A_filterFor(const uint32_t bandwidth)
{
    // Narrowest first, half bandwidths in Hz
    static const uint16_t HALF_BW[] = { 2000, 3000, 4500, 6000, 7500 };
    static const uint8_t FILTER[] = {
        AK2365A_BPF_2, AK2365A_BPF_3,   AK2365A_BPF_4p5,
        AK2365A_BPF_6, AK2365A_BPF_7p5,
    };

    for (size_t i = 0; i < ARRAY_SIZE(HALF_BW); i++) {
        if (bandwidth <= (2U * HALF_BW[i]))
            return FILTER[i];
    }

    return -ENOTSUP;
}

int AK2365A_levelFor(const uint32_t deviation)
{
    // Twice the nominal deviation of each level
    static const uint32_t NARROW_MAX = 3000;
    static const uint32_t WIDE_MAX = 6000;

    if (deviation <= NARROW_MAX)
        return AK2365A_BAND_NARROW;
    if (deviation <= WIDE_MAX)
        return AK2365A_BAND_WIDE;

    return -ENOTSUP;
}
