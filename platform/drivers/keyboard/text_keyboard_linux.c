/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/text_keyboard.h"
#include "emulator/sdl_engine.h"
#include "emulator/emulator.h"

void textKbd_show(bool show)
{
    sdlEngine_showTextInput(show);
    if (!show)
        emulator_dropChars();
}

char textKbd_getChar(void)
{
    /* Text scripted from the command shell comes before the keyboard. */
    const char c = emulator_getChar();
    if (c != '\0')
        return c;

    return sdlEngine_getChar();
}
