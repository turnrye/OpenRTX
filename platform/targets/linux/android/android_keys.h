/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ANDROID_KEYS_H
#define ANDROID_KEYS_H

#include <stdbool.h>
#include "interfaces/keyboard.h"

/**
 * Thread-safe function returning the radio keys the phone's hardware keys
 * press: volume down is MONI, which opens the macro menu, and back is ESC. A
 * press shorter than the time between two calls is still reported, once.
 *
 * @return a keyboard_t bit field with the keys currently being pressed.
 */
keyboard_t androidKeys_getKeys(void);

/**
 * Thread-safe check of the hardware PTT: volume up or the camera key.
 *
 * @return true while one of them is held.
 */
bool androidKeys_getPtt(void);

#endif /* ANDROID_KEYS_H */
