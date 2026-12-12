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

#define RX610_EXTAL_HZ  12288000UL      /* X300 */

#define CONFIG_RTC

/* Head link (SCI1, P25/P26) and the [DATA] update port (SCI5, PC6/PC7) run
 * at 38400 8N1 with the stock register values. */
#define LINK_SCI            1
#define UPDATE_SCI          5
#define SCI_BRR_38400       0x13
#define SCI_SEMR_38400      0x10

#endif /* HWCONFIG_H */
