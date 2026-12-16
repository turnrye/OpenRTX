/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/touch.h"
#include "emulator/sdl_engine.h"
#include "emulator/emulator.h"

bool touch_getPoint(struct touchPoint *point)
{
    /* A touch scripted from the command shell comes before the pointer. */
    if (emulator_getTouch(point))
        return true;

    return sdlEngine_getTouch(point);
}

bool touch_cancelled(void)
{
    return sdlEngine_touchCancelled();
}
