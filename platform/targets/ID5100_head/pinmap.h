/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef PINMAP_H
#define PINMAP_H

#include "stm32f1xx.h"

/*
 * Icom ID-5100 controller head (STM32F101VFT6, LQFP100) pin map.
 *
 * Sources: the reset handler of the stock head firmware (it programs every
 * GPIO CRL/CRH/ODR before anything else), the stock drivers that use each
 * pin, and the CONTROLLER CPU port allocation table of the service manual
 * (p.4-6, signal names in brackets). LQFP100 pin numbers in parentheses.
 */

/* LCD: 8-bit 8080 bus on FSMC bank 1, NE1 (all AF push-pull) */
#define LCD_D0 GPIOD, 14 /* (61) LCDD0, FSMC_D0 */
#define LCD_D1 GPIOD, 15 /* (62) LCDD1, FSMC_D1 */
#define LCD_D2 GPIOD, 0  /* (81) LCDD2, FSMC_D2 */
#define LCD_D3 GPIOD, 1  /* (82) LCDD3, FSMC_D3 */
#define LCD_D4 GPIOE, 7  /* (38) LCDD4, FSMC_D4 */
#define LCD_D5 GPIOE, 8  /* (39) LCDD5, FSMC_D5 */
#define LCD_D6 GPIOE, 9  /* (40) LCDD6, FSMC_D6 */
#define LCD_D7 GPIOE, 10 /* (41) LCDD7, FSMC_D7 */
#define LCD_RD GPIOD, 4  /* (85) FSMC_NOE */
#define LCD_WR GPIOD, 5  /* (86) LCDWR0, FSMC_NWE */
#define LCD_CS GPIOD, 7  /* (88) LCDCS, FSMC_NE1 */
#define LCD_RS GPIOD, 11 /* (58) LCDCD, FSMC_A16: H = data */
#define LCD_RST GPIOA, 7 /* (32) LCDRST, active low */

/* LCD backlight: DAC channel 1 output, 8-bit right aligned (DHR8R1) */
#define LCD_BKLIGHT GPIOA, 4 /* (29) DIM_DA */

/* Touch panel controller, ADS7843-style serial interface, bit-banged */
#define TOUCH_DIN GPIOC, 13  /* (7)  TWDTX, MCU -> controller */
#define TOUCH_CS GPIOC, 8    /* (65) TWCS, active low */
#define TOUCH_BUSY GPIOC, 9  /* (66) TWBUSY, H = busy */
#define TOUCH_PIRQ GPIOC, 10 /* (78) TWPIRQ, L = touched */
#define TOUCH_CLK GPIOC, 11  /* (79) TWDCLC */
#define TOUCH_DOUT GPIOC, 12 /* (80) TWDRX, controller -> MCU */

/* Rotary encoders, inputs with pull-up */
#define L_DIAL_B GPIOB, 12 /* (51) L_DIALB, Band A [DIAL] phase B */
#define L_DIAL_A GPIOB, 13 /* (52) L_DIALA, Band A [DIAL] phase A */
#define R_DIAL_B GPIOB, 14 /* (53) R_DIALB, Band B [DIAL] phase B */
#define R_DIAL_A GPIOB, 15 /* (54) R_DIALA, Band B [DIAL] phase A */

/* Potentiometers and sensors on ADC1 */
#define AIN_R_VOL GPIOC, 0 /* (15) R_VOLV, Band B [VOL], ADC_IN10 */
#define AIN_R_SQL GPIOC, 1 /* (16) R_SQLV, Band B [SQL], ADC_IN11 */
#define AIN_L_VOL GPIOC, 2 /* (17) L_VOLV, Band A [VOL], ADC_IN12 */
#define AIN_L_SQL GPIOC, 3 /* (18) L_SQLV, Band A [SQL], ADC_IN13 */
#define AIN_TEMP GPIOC, 4  /* (33) TEMP, LCD temperature sense, ADC_IN14 */

/* Link to the main unit: USART3 */
#define MAIN_TX GPIOB, 10 /* (47) FLTXD */
#define MAIN_RX GPIOB, 11 /* (48) FLRXD */

/* GPS module: USART2 */
#define GPS_TX GPIOA, 2    /* (25) G_TXD */
#define GPS_RX GPIOA, 3    /* (26) G_RXD */
#define GPS_RESET GPIOA, 5 /* (30) G_RES, L = reset */
#define GPS_PWR GPIOA, 6   /* (31) GPSC, L = GPS powered */

/*
 * Board variant straps, inputs (read once at boot by the stock firmware into
 * a flags byte, active low). PC14 low selects the alternate GPS wiring where
 * PE13 is an EXTI input instead of an output.
 */
#define STRAP_0 GPIOC, 14 /* (8)  pull-up */
#define STRAP_1 GPIOC, 15 /* (9)  pull-up */
#define STRAP_2 GPIOD, 9  /* (56) floating */
#define STRAP_3 GPIOD, 12 /* (59) floating */
#define GPS_AUX GPIOE, 13 /* (44) pull-up, see STRAP_0 */

/*
 * Recovery key (S7, MAN_RES) read at power-on to enter the Icom loader, see
 * icom_loader.c. Its GPIO is not identified yet: the service manual port
 * table does not list it and the stock application reads no input at boot
 * for it. Candidates are the inputs polled into the flags byte sent to the
 * main unit: PC15, PD9, PD12 (PC14 also selects the GPS wiring). Define
 * LOADER_KEY once confirmed on hardware, e.g.
 *     #define LOADER_KEY GPIOD, 9
 */

/*
 * Reset-time GPIO configuration of the stock firmware: CRL, CRH and ODR of
 * every port, ODR including the pull-ups the stock init enables right after
 * (PB12-15 encoders, PC14-15 straps). Unused pins are outputs driven low.
 * Applying it as-is puts the board in the electrical state Icom validated.
 *
 *   PA: 0,1 out | 2,3 in (USART2) | 4 analog (DAC) | 5,6 in (GPS ctl) |
 *       7 out (LCDRST) | 8 out | 9 AF (USART1 TX, unused) | 10 in |
 *       11,12 out | 13,14 SWD | 15 JTDI
 *   PB: 0,1 out | 2-4 in (BOOT1, JTDO, NJTRST) | 5-8 out | 9 AF (TIM4_CH4,
 *       never started) | 10 AF / 11 in (USART3) | 12-15 in pull-up (dials)
 *   PC: 0-4 analog | 5-7 out | 8 out (TWCS) | 9,10 in | 11 out | 12 in |
 *       13 out | 14,15 in pull-up (straps)
 *   PD: FSMC AF on 0,1,4,5,7,11,14,15 | 9,12 in (straps) | others out
 *   PE: 0,1 out | 2-6 in pull-down | 7-10 AF (FSMC) | 11,12 out |
 *       13 in pull-up | 14,15 out
 */
#define HEAD_GPIOA_CRL 0x34404433
#define HEAD_GPIOA_CRH 0x888334B3
#define HEAD_GPIOA_ODR 0x0000
#define HEAD_GPIOB_CRL 0x33388833
#define HEAD_GPIOB_CRH 0x88884BB3
#define HEAD_GPIOB_ODR 0xF000
#define HEAD_GPIOC_CRL 0x33300000
#define HEAD_GPIOC_CRH 0x88343443
#define HEAD_GPIOC_ODR 0xC100
#define HEAD_GPIOD_CRL 0xB3BB33BB
#define HEAD_GPIOD_CRH 0xBB34B343
#define HEAD_GPIOD_ODR 0x0000
#define HEAD_GPIOE_CRL 0xB8888833
#define HEAD_GPIOE_CRH 0x33833BBB
#define HEAD_GPIOE_ODR 0x2000

#endif /* PINMAP_H */
