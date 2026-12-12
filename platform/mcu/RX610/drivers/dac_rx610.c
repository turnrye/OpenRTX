/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "dac_rx610.h"
#include "interfaces/arch_registers.h"

#define DA_DADR(ch) REG16(0x000880C0u + 2u * (ch))
#define DA_DACR REG8(0x000880C4u)
#define DA_DADPR REG8(0x000880C5u)
#define MSTPCRA_DA (1u << 19)

/* DAOE1 and DAOE0 set, DAE (bit 5) clear, the reserved bits 4-0 written 1:
 * the value the ID-5100's stock firmware writes at power-on
 * (FUN_fff2470d, icom-id5100 analysis/firmware-maps/tone-encode.md) */
#define DACR_BOTH_ON 0xDFu

void dacRx610_init()
{
    SYSTEM_MSTPCRA &= ~MSTPCRA_DA;
    DA_DADPR = 0; /* right-aligned data */
    DA_DADR(0) = DAC_RX610_MID;
    DA_DADR(1) = DAC_RX610_MID;
    DA_DACR = DACR_BOTH_ON;
}

void dacRx610_write(uint8_t ch, uint16_t value)
{
    DA_DADR(ch) = value;
}
