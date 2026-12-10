/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * CAT debug commands driving the UI without hands on the radio:
 *
 * - ZZKP <keys> <long>: press keys, the bitmask of interfaces/keyboard.h, in
 *   hexadecimal, as a short (0) or long (1) press. The UI takes it as if the
 *   keypad sent it.
 */

#include "core/cat/debug.hpp"
#include "core/event.h"
#include "core/input.h"
#include "core/ui.h"
#include <array>
#include <cerrno>

// Highest key bitmask: the keys field of a keyboard message is 29 bits wide
static constexpr uint32_t KEYS_MAX = (1u << 29) - 1;

/**
 * ZZKP: press keys.
 *
 * @param req: request: the keys, then 0 for a short press or 1 for a long
 * one.
 * @param answer: answer, none.
 * @return 0 on success, -EINVAL for bad parameters, -EBUSY if the UI's event
 * queue is full.
 */
static int catDebugKeyPress(const CatRequest &req, CatAnswer &answer)
{
    (void)answer;

    std::array<uint32_t, 2> values;
    int count = cat_debugParseHex(req, values.data(), values.size());
    if ((count != 2) || (values[0] == 0) || (values[0] > KEYS_MAX)
        || (values[1] > 1))
        return -EINVAL;

    kbd_msg_t msg;
    msg.value = 0;
    msg.keys = values[0];
    msg.long_press = values[1];

    if (ui_pushEvent(EVENT_KBD, msg.value) == false)
        return -EBUSY;

    return 0;
}

static CatDebugCommand uiCommands[] = {
    { { 'K', 'P' }, catDebugKeyPress, nullptr },
};

void cat_debugUiInit()
{
    for (auto &cmd : uiCommands)
        cat_debugRegister(cmd);
}
