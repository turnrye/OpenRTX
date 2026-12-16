/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SDL_ENGINE_H
#define SDL_ENGINE_H

#include "interfaces/keyboard.h"
#include "interfaces/touch.h"
#include "SDL2/SDL.h"
#include <stdbool.h>
#include <stdint.h>
#include "core/chan.h"

/*
 * Screen dimensions, adjust basing on the size of the screen you need to
 * emulate
 */
#ifndef CONFIG_SCREEN_WIDTH
#define CONFIG_SCREEN_WIDTH 160
#endif

#ifndef CONFIG_SCREEN_HEIGHT
#define CONFIG_SCREEN_HEIGHT 128
#endif

#ifdef CONFIG_PIX_FMT_RGB565
#define PIXEL_FORMAT SDL_PIXELFORMAT_RGB565
#define PIXEL_SIZE uint16_t
#else
#define PIXEL_FORMAT SDL_PIXELFORMAT_ARGB8888
#define PIXEL_SIZE uint32_t
#endif

/**
 * Initialize the SDL engine. Must be called in the Main Thread.
 */
void sdlEngine_init();

/**
 * SDL main loop. Must be called in the Main Thread.
 */
void sdlEngine_run();

/**
 * Wait until the SDL main loop has served a screenshot request.
 *
 * @param id: nonzero id of the request, sent as the user code of its
 * SDL_Screenshot_Event. Each request needs an id of its own.
 * @param timeout: maximum time to wait, in milliseconds.
 * @return zero if the screenshot was saved, -EIO if saving it failed and
 * -ETIMEDOUT on timeout.
 */
int sdlEngine_waitScreenshot(int32_t id, uint32_t timeout);

/**
 * Thread-safe function returning a hash of the last frame received from the
 * display driver, used to tell when the screen content has settled.
 *
 * @param count: filled with the number of frames received so far, so that the
 * caller can tell a new frame from the previous one.
 * @return the 64-bit FNV-1a hash of the last frame.
 */
uint64_t sdlEngine_getFrameHash(uint32_t *count);

/**
 * Thread-safe check to verify if the application entered the SDL main loop.
 *
 * @return true after sdl_task() started.
 */
bool sdlEngine_ready();

/**
 * Check whether the display driver was given bands since the window last
 * took the screen. The driver hands a whole frame over with its last band; a
 * repaint of a few bands stops short of it.
 *
 * @return true if it was.
 */
bool sdlDisplay_bandsPending();

/**
 * Copy the screen with the bands the display driver was given so far.
 *
 * @param pixels: the window's pixels, a whole screen.
 */
void sdlDisplay_takeBands(void *pixels);

/**
 * Thread-safe function returning the keys currently being pressed.
 *
 * @return a keyboard_t bit field with the keys currently being pressed.
 */
keyboard_t sdlEngine_getKeys();

/**
 * Thread-safe function reading the touch panel the pointer emulates over the
 * display. A touch shorter than the time between two calls is still reported,
 * once.
 *
 * @param point: filled with the touched position, in display pixels.
 * @return true while the display is touched.
 */
bool sdlEngine_getTouch(struct touchPoint *point);

/**
 * Thread-safe function showing or hiding the text keyboard: the on-screen
 * one of a phone, or the PC keyboard typing text instead of pressing radio
 * keys. Typed characters are kept only while it shows.
 *
 * @param show: true to show it.
 */
void sdlEngine_showTextInput(bool show);

/**
 * Thread-safe function returning the next character typed on the text
 * keyboard.
 *
 * @return an ASCII character, '\b' for backspace, '\n' for enter, or zero
 * when nothing was typed.
 */
char sdlEngine_getChar();

/**
 * Thread-safe function ending the touch in progress without a tap, for a
 * touch the host took over and will never report as lifted.
 */
void sdlEngine_cancelTouch();

/**
 * Thread-safe function telling whether the last touch was cancelled. Reading
 * it clears it.
 *
 * @return true if it was.
 */
bool sdlEngine_touchCancelled();

/**
 * Thread-safe function returning the size the screen should have: that of
 * the window for a resizable screen, the fixed one otherwise.
 *
 * @param width: filled with the width in pixels.
 * @param height: filled with the height in pixels.
 */
void sdlEngine_getScreenSize(uint16_t *width, uint16_t *height);

/**
 * Thread-safe function telling the window the size of the frames the display
 * driver hands over from now on.
 *
 * @param width: width in pixels.
 * @param height: height in pixels.
 */
void sdlEngine_setFrameSize(uint16_t width, uint16_t height);

/**
 * Thread-safe function asking the window to take a size, as a user dragging
 * its border or turning a phone does.
 *
 * @param width: width in window pixels, not zero.
 * @param height: height in window pixels.
 */
void sdlEngine_resizeWindow(uint16_t width, uint16_t height);

#endif /* SDL_ENGINE_H */
