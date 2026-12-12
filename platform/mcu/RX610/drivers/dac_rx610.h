/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef DAC_RX610_H
#define DAC_RX610_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The RX610's 10-bit D/A converter, both channels (DA0 = P66, DA1 = P67).
 * The data is right-aligned (DADPR.DPSEL = 0) and 0x200 is mid-scale.
 */

enum {
    DAC_RX610_MID = 0x200, ///< Mid-scale: the output at rest
};

/**
 * Release the D/A and enable both outputs at mid-scale, once at power-on.
 * The outputs stay enabled: a signal ends by writing mid-scale back.
 */
void dacRx610_init();

/**
 * Write one channel.
 *
 * @param ch: channel, 0 or 1.
 * @param value: 10-bit value.
 */
void dacRx610_write(uint8_t ch, uint16_t value);

#ifdef __cplusplus
}
#endif

#endif // DAC_RX610_H
