/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "base/Gesture.hpp"
#include "core/graphics.h"

#include <algorithm>
#include "interfaces/keyboard.h"
#include <cstdlib>

namespace ortxui
{

int16_t Gesture::dragStep()
{
    return static_cast<int16_t>(GFX_SCREEN_HEIGHT / 10);
}

int16_t Gesture::tapSlop()
{
    return static_cast<int16_t>(dragStep() / 2);
}

int16_t Gesture::swipeBack()
{
    return static_cast<int16_t>(
        std::min<int32_t>(GFX_SCREEN_WIDTH, GFX_SCREEN_HEIGHT) / 3);
}

bool Gesture::drag(const Point &p, Event &out)
{
    const int16_t dy = static_cast<int16_t>(p.y - anchor.y);
    if (std::abs(dy) < dragStep())
        return false;

    /* The content follows the finger: dragging up moves down the list. */
    const bool up = (dy < 0);
    anchor.y = static_cast<int16_t>(anchor.y + (up ? -dragStep() : dragStep()));
    out = Event();
    out.kind = EvKind::Encoder;
    out.encoder = up ? 1 : -1;
    return true;
}

bool Gesture::update(bool touched, const Point &p, Event &out)
{
    if (!touched) {
        const int16_t dx = static_cast<int16_t>(last.x - anchor.x);
        const int16_t dy = static_cast<int16_t>(last.y - anchor.y);
        const bool tap = (phase == Phase::Undecided)
                      && (std::abs(dx) <= tapSlop())
                      && (std::abs(dy) <= tapSlop());
        phase = Phase::Idle;
        if (!tap)
            return false;

        out = Event();
        out.kind = EvKind::Tap;
        out.pos = anchor;
        return true;
    }

    last = p;
    switch (phase) {
        case Phase::Idle:
            anchor = p;
            phase = Phase::Undecided;
            return false;

        case Phase::Undecided: {
            const int16_t dx = static_cast<int16_t>(p.x - anchor.x);
            const int16_t dy = static_cast<int16_t>(p.y - anchor.y);
#ifndef CONFIG_TOUCH_HOST_BACK
            /* Left to the host where it has a back gesture of its own, which
             * arrives as the ESC key. */
            if ((dx >= swipeBack()) && (dx > (2 * std::abs(dy)))) {
                phase = Phase::Done;
                out = Event();
                out.kind = EvKind::Key;
                out.keys = KEY_ESC;
                return true;
            }
#endif

            if ((std::abs(dy) < dragStep()) || (std::abs(dy) < std::abs(dx)))
                return false;

            phase = Phase::Dragging;
            return drag(p, out);
        }

        case Phase::Dragging:
            return drag(p, out);

        case Phase::Done:
        default:
            return false;
    }
}

} // namespace ortxui
