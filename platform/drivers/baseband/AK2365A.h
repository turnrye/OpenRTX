/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef AK2365A_H
#define AK2365A_H

#include "peripherals/gpio.h"
#include "peripherals/spi.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * IF filter selection, value is BPF_BW[2:0]. BPF_BW[1:0] are bits 3-2 of
 * register 0x01, BPF_BW[2] is bit 7 of register 0x0B. Bandwidths are the
 * -6dB points around the 450kHz IF.
 */
enum AK2365A_BPF
{
    AK2365A_BPF_7p5 = 4,    ///< F0, BPF_BW = 1xx, +/-7.5kHz
    AK2365A_BPF_6   = 0,    ///< F1, BPF_BW = 000, +/-6kHz
    AK2365A_BPF_4p5 = 1,    ///< F2, BPF_BW = 001, +/-4.5kHz
    AK2365A_BPF_3   = 2,    ///< F3, BPF_BW = 010, +/-3kHz
    AK2365A_BPF_2   = 3,    ///< F4, BPF_BW = 011, +/-2kHz
};

/**
 * Level of the demodulated signal at the AUDIOOUT pin, the BAND bit of
 * register 0x01: 100 mVrms for a deviation of +/-1.5 kHz, or for one of
 * +/-3 kHz. Datasheet MS1591-E-03, description of Control Register 1; the
 * same text is on page 18 of the AK2365 datasheet, MS1453-E-02.
 */
enum AK2365A_BAND
{
    AK2365A_BAND_NARROW = 0,    ///< 100 mVrms at +/-1.5kHz deviation
    AK2365A_BAND_WIDE   = 1,    ///< 100 mVrms at +/-3kHz deviation
};

/**
 * Fields of Control Register 1, address 0x01. Datasheet MS1591-E-03,
 * description of the registers.
 */
#define AK2365A_REG01_BS(x)          (((x) & 0x07) << 5)  ///< Operation mode
#define AK2365A_REG01_BS_MASK        AK2365A_REG01_BS(7)
#define AK2365A_REG01_BAND           (1 << 4)             ///< Wide demodulated level
#define AK2365A_REG01_BAND_MASK      AK2365A_REG01_BAND
#define AK2365A_REG01_BPF_BW(x)      (((x) & 0x03) << 2)  ///< BPF_BW[1:0]
#define AK2365A_REG01_BPF_BW_MASK    AK2365A_REG01_BPF_BW(3)
#define AK2365A_REG01_LOFREQ(x)      ((x) & 0x03)         ///< Local oscillator
#define AK2365A_REG01_LOFREQ_MASK    AK2365A_REG01_LOFREQ(3)

/**
 * AK2365A device data.
 */
struct ak2365a
{
    const struct spiDevice *spi;   ///< SPI bus device driver
    const struct gpioPin   cs;     ///< Chip select gpio
    const struct gpioPin   res;    ///< Reset gpio
};


/**
 * Initialise the FM detector IC.
 *
 * @param dev: pointer to device data.
 */
void AK2365A_init(const struct ak2365a *dev);

/**
 * Terminate the driver and set the IC in reset state.
 *
 * @param dev: pointer to device data.
 */
void AK2365A_terminate(const struct ak2365a *dev);

/**
 * Set the bandwidth of the internal IF filter.
 *
 * @param dev: pointer to device data.
 * @param bw: bandwidth.
 */
void AK2365A_setFilterBandwidth(const struct ak2365a *dev, const uint8_t bw);

/**
 * Set the level of the demodulated signal. AK2365A_setFilterBandwidth()
 * leaves it narrow. The level shares register 0x01 with the two low bits of
 * the filter bandwidth and the driver keeps no state, so the bandwidth in
 * use is given again.
 *
 * @param dev: pointer to device data.
 * @param bw: bandwidth of the IF filter in use.
 * @param band: level of the demodulated signal.
 */
void AK2365A_setDemodLevel(const struct ak2365a *dev, const uint8_t bw,
                           const enum AK2365A_BAND band);

/**
 * Narrowest IF filter that passes a signal: the filter's bandwidth, twice
 * the half bandwidths of enum AK2365A_BPF, is at least the one asked.
 *
 * @param bandwidth: IF bandwidth the signal needs, in Hz.
 * @return the filter, an enum AK2365A_BPF, or -ENOTSUP if it is wider than
 * the widest filter.
 */
int AK2365A_filterFor(const uint32_t bandwidth);

/**
 * Level of the demodulated signal for a peak deviation: the narrow level
 * up to twice its nominal deviation, +/-3kHz, the wide one up to twice
 * its own, +/-6kHz. On a CS7000-PLUS the narrow level was measured to clip
 * the ADC at +/-4.75kHz and the wide one to be clean at +/-6kHz.
 *
 * @param deviation: peak deviation of the signal, in Hz.
 * @return the level, an enum AK2365A_BAND, or -ENOTSUP if the deviation is
 * beyond the wide level.
 */
int AK2365A_levelFor(const uint32_t deviation);

#ifdef __cplusplus
}
#endif

#endif /* AK2365A_H */
