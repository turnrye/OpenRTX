/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ICOM_LOADER_H
#define ICOM_LOADER_H

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Glue with the resident loader of the ID-5100 head, which stays in flash at
 * 0x08000000-0x08003FFF. On every boot the loader sets up the clocks and the
 * GPIOs, then calls the address stored at 0x080BF7FC: here, the application
 * entry defined in icom_loader.c.
 */

/**
 * Stop OpenRTX and run the loader in update mode, as the stock firmware does
 * when asked to: the head can then be reflashed over its cable. Interrupts
 * are disabled and the stack is reset first, so it can be called from any
 * thread.
 */
void icomLoader_enter() __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#endif /* ICOM_LOADER_H */
