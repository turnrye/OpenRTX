/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef GPS_ID5100_H
#define GPS_ID5100_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * GPS module of the ID-5100 head: a MediaTek MT333x-class receiver on USART2,
 * power switched by GPSC. Powering up runs the stock configuration sequence
 * (PMTK commands) before NMEA sentences are handed out.
 */

/**
 * Set up USART2 and the control pins, with the module powered off.
 */
void gpsId5100_init();

/**
 * Power the module off and release USART2.
 */
void gpsId5100_terminate();

/**
 * Power the module up and start its configuration.
 *
 * @param priv: unused.
 */
void gpsId5100_enable(void *priv);

/**
 * Power the module off.
 *
 * @param priv: unused.
 */
void gpsId5100_disable(void *priv);

/**
 * Advance the power-up sequence and get the next received NMEA sentence.
 * Non-blocking, apart from sending a configuration command (about 50ms).
 *
 * @param priv: unused.
 * @param buf: destination buffer.
 * @param maxLength: size of the destination buffer.
 * @return sentence length, zero if none is ready, -1 if it did not fit.
 */
int gpsId5100_getNmeaSentence(void *priv, char *buf, const size_t maxLength);

#ifdef __cplusplus
}
#endif

#endif /* GPS_ID5100_H */
