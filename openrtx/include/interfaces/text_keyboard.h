/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef TEXT_KEYBOARD_H
#define TEXT_KEYBOARD_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Text keyboard of a target that has one beside the radio keypad, such as the
 * on-screen keyboard of a phone. Targets with one define CONFIG_TEXT_KEYBOARD
 * and the UI then types text with it instead of by multi-tap.
 */

/**
 * Show or hide the text keyboard. Asking for the state it is already in does
 * nothing, so the UI calls this on every update.
 *
 * @param show: true while the UI has a text or digit entry open.
 */
void textKbd_show(bool show);

/**
 * Get the next character typed on the text keyboard.
 *
 * @return an ASCII character, '\b' for delete back, '\n' for enter, or zero
 * when nothing was typed.
 */
char textKbd_getChar(void);

#ifdef __cplusplus
}
#endif

#endif /* TEXT_KEYBOARD_H */
