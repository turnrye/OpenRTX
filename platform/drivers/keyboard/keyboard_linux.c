/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdint.h>
#include "interfaces/keyboard.h"
#include "emulator/sdl_engine.h"
#include "emulator/emulator.h"
#ifdef __ANDROID__
#include "android/android_keys.h"
#endif

void kbd_init()
{
}

keyboard_t kbd_getKeys()
{
    keyboard_t keys = 0;

    //this pulls in emulated keypresses from the command shell
    keys |= emulator_getKeys();
    keys |= sdlEngine_getKeys();
#ifdef __ANDROID__
    keys |= androidKeys_getKeys();
#endif

    return keys;
}

