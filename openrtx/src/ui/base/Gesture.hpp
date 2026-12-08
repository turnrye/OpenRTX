/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef ORTX_UI_GESTURE_HPP
#define ORTX_UI_GESTURE_HPP

#ifndef __cplusplus
#error This header is C++ only!
#endif

#include <cstdint>
#include "base/Event.hpp"
#include "render/Geometry.hpp"
#include "hwconfig.h"

namespace ortxui
{

/**
 * Turns the state of a touch panel, read once per UI tick, into UI events.
 *
 * A touch released where it started is a Tap. A vertical drag steps the knob
 * once per DRAG_STEP of travel, the content following the finger, so it moves
 * whatever the knob moves. A swipe to the right goes back, as ESC does.
 */
class Gesture
{
public:
    /** Constructor. */
    Gesture() = default;

    /** Destructor. */
    ~Gesture() = default;

    /**
     * Take the panel state of one UI tick.
     *
     * @param touched: whether the panel is touched.
     * @param p: touched position, in screen coordinates.
     * @param out: the event, when there is one.
     * @return true when a new event is ready.
     */
    bool update(bool touched, const Point &p, Event &out);

    /** Forget the touch in progress: it is neither a tap nor a drag. */
    void cancel()
    {
        phase = Phase::Idle;
    }

    /**
     * Get the vertical travel of one knob step.
     *
     * @return the travel in pixels, a tenth of the screen's height.
     */
    static int16_t dragStep();

    /**
     * Get the travel within which a touch is still a tap.
     *
     * @return the travel in pixels, half a knob step.
     */
    static int16_t tapSlop();

    /**
     * Get the rightward travel of a swipe back.
     *
     * @return the travel in pixels, a third of the screen's short side.
     */
    static int16_t swipeBack();

private:
    /** What the touch in progress turned out to be. */
    enum class Phase : uint8_t {
        Idle,      ///< Not touched
        Undecided, ///< Touched, not moved far enough to tell
        Dragging,  ///< Vertical drag, stepping the knob
        Done,      ///< Swiped back; nothing more until released
    };

    /**
     * Step the knob when a drag has travelled far enough.
     *
     * @param p: touched position.
     * @param out: the knob step.
     * @return true when the drag made a step.
     */
    bool drag(const Point &p, Event &out);

    Point anchor = { 0, 0 };   ///< Where the touch, or the last step, was
    Point last = { 0, 0 };     ///< Last touched position
    Phase phase = Phase::Idle; ///< State of the touch in progress
};

} // namespace ortxui

#endif /* ORTX_UI_GESTURE_HPP */
