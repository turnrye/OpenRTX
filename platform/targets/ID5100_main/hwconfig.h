/*
 * SPDX-FileCopyrightText: Copyright 2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Icom ID-5100 main unit (Renesas RX610): the radio half of OpenRTX. The UI
 * runs on the controller head, linked over SCI1.
 */
#ifndef HWCONFIG_H
#define HWCONFIG_H

#include "peripherals/i2c.h"

#define RX610_EXTAL_HZ 12288000UL /* X300 */

#define CONFIG_RTC

#ifdef __cplusplus
extern "C" {
#endif

/* The S-35390A RTC (IC302) on its own bit-banged I2C bus, RTC_SCL = P35 and
 * RTC_SDA = P36, as the stock MAIN firmware: rtc_S35390A.cpp's bus. */
extern const struct i2cDevice rtc_i2c;

/**
 * Set up the RTC's bus and clock out a stuck slave, before rtc_init().
 */
void rtcI2c_init();

#ifdef __cplusplus
}
#endif

/* A mobile radio on a DC supply */
#define CONFIG_BAT_NONE

/* Two receivers: a second tuner, receiving beside the selected one */
#define CONFIG_DUAL_RX

/* Head link (SCI1, P25/P26) and the [DATA] update port (SCI5, PC6/PC7) run
 * at 38400 8N1.
 *
 * The SCI clock is PCLK, and the boot block leaves SCKCR at 0x01820100, PCK
 * x4 of the 12.288 MHz crystal: PCLK = 49.152 MHz. Stock's register values
 * (BRR 0x13, SEMR 0x10) were computed for a 12.288 MHz SCI clock and give
 * 153600 here, four times too fast, so they cannot be copied as they are.
 * 38400 needs PCLK / (32 * 40): BRR = 0x27 with SEMR's double-speed bit off.
 * Confirmed on a real main unit (campaign.md, 2026-12-13). */
#define LINK_SCI 1
#define UPDATE_SCI 5
#define SCI_BRR_38400 0x27
#define SCI_SEMR_38400 0x00

/* The C5517 DSP link (SCI3, P15/P16/P17, clock-synchronous at the stock
 * 768 kbit/s: SMR 0x81, BRR 3 with PCLK/4, LSB-first wire order, see
 * dsp_host.c). P14 is the DSP_STB byte strobe, P33 the DSP_REQ interrupt,
 * both driven from dsp_host.c. */
#define DSP_SCI 3

/* The TX DAC's gain is negative: a positive count lowers the carrier
 * (id5100-dsp docs/protocol.md, measured -47 mHz per count on 2 m, -44 on
 * 70 cm), so symbols sent as they are go out inverted. The DSP's TX
 * polarity (POL_TX) is set for M17 and every PHY profile; `dsp m17 pol tx`
 * overrides it (the bench, 2026-12-18: M17 and D-STAR decoded only with
 * it). */
#define DSP_TX_DAC_INVERTED 1

/*
 * The FM discriminators' polarity as the DSP's demodulators see it, per
 * receiver and band: the first LO's injection side sets it, so it differs
 * between VHF and UHF. 1 inverted, 0 normal, -1 not measured: the DSP finds
 * it from the syncwords (PARAM_PHY_POL_AUTO, on for both receivers). The
 * main sends the measured ones as PARAM_M17_POL's RX bits (the polarity a
 * mode starts from) at setup, after every hello and when a receiver moves
 * between VHF and UHF (dsp_host.c). Measured on the bench, 2026-12-18 (DMR
 * call vectors, 504 of 504 frames each; dsp m17 st "phy pol ... found"):
 * A on 446.000 inverted, A on 145.500 normal, B on 446.000 normal, B on
 * 145.500 inverted. The two receivers use opposite injection sides.
 */
#define DSP_RX_DISC_A_VHF 0
#define DSP_RX_DISC_A_UHF 1
#define DSP_RX_DISC_B_VHF 1
#define DSP_RX_DISC_B_UHF 0
/** From this frequency up a receiver is on UHF */
#define DSP_RX_DISC_UHF_HZ 300000000UL

#endif /* HWCONFIG_H */
