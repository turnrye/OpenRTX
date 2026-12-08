/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "core/state.h"
#include "sdl_engine.h"
#include "emulator.h"

chan_t fb_sync;              // Shared channel to receive frame buffer updates
Uint32 SDL_Screenshot_Event; // Shared custom SDL event to request a screenshot
Uint32 SDL_Backlight_Event;  // Shared custom SDL event to change backlight

static SDL_Window *window;
static SDL_Renderer *renderer;
static SDL_Texture *displayTexture;

/** Id of the last synchronous screenshot request served by the SDL thread. */
static int32_t screenshotDoneId;

/** Outcome of that request: zero, or -EIO if saving failed. */
static int screenshotResult;

/** Lock of frameHash and frameCount. */
static SDL_mutex *frameLock;

/** Hash of the last frame received from the display driver. */
static uint64_t frameHash;

/** Frames received from the display driver so far. */
static uint32_t frameCount;

#define FNV_OFFSET_BASIS 0xcbf29ce484222325ULL ///< 64-bit FNV-1a basis
#define FNV_PRIME 0x100000001b3ULL             ///< 64-bit FNV-1a prime

#ifdef CONFIG_SCREEN_RESIZABLE
/*
 * A resizable screen fills the window: it has as many pixels as give its
 * short side SCREEN_SHORT_SIDE of them, so the UI keeps its size on the glass
 * whichever way the window or the phone is turned.
 */
#define SCREEN_SHORT_SIDE 240 ///< Short side of the screen, in pixels
#define SCREEN_START_W 240    ///< Width the window opens with
#define SCREEN_START_H 320    ///< Height the window opens with
#else
#define SCREEN_START_W CONFIG_SCREEN_WIDTH
#define SCREEN_START_H CONFIG_SCREEN_HEIGHT
#endif

/** Window pixels per screen pixel: a tall screen still fits a laptop. */
#define WINDOW_SCALE ((SCREEN_START_H > 128) ? 2 : 3)

/** Typed characters kept until the UI reads them. */
#define TEXTQ_LEN 32

static bool ready = false;  // Signal if the main loop is ready
static keyboard_t sdl_keys; // Store the keyboard status

/** Part of the window showing the display. */
static SDL_Rect displayRect;

static int screenW = SCREEN_START_W; ///< Width the screen should have
static int screenH = SCREEN_START_H; ///< Height the screen should have
static int frameW = SCREEN_START_W;  ///< Width of the frame last drawn
static int frameH = SCREEN_START_H;  ///< Height of the frame last drawn
static int wantedW;                  ///< Window width asked for, 0 for none
static int wantedH;                  ///< Window height asked for

/** The last frame shown, kept to redraw the window when it changes. */
static PIXEL_SIZE lastFrame[CONFIG_SCREEN_WIDTH * CONFIG_SCREEN_HEIGHT];

/** Lock of the typed characters. */
static SDL_mutex *textLock;

static char textq[TEXTQ_LEN]; ///< Typed characters, a ring
static uint8_t textqRd;       ///< Next character to read
static uint8_t textqWr;       ///< Next free place
static bool textWanted;       ///< The UI asks for the text keyboard
static bool textShown;        ///< The text keyboard is up; SDL thread only

/** Lock of the touch panel state. */
static SDL_mutex *touchLock;

/** Position of the pointer on the display, in display pixels. */
static struct touchPoint touchPos;

/** The pointer is down on the display. */
static bool touchDown;

/** A touch began since the panel was last read. */
static bool touchLatched;

/** The touch ended by sdlEngine_cancelTouch(), until the UI reads it. */
static bool touchCancelled;

static bool sdk_key_code_to_key(SDL_Keycode sym, keyboard_t *key)
{
    switch (sym) {
        case SDLK_0:
            *key = KEY_0;
            return true;

        case SDLK_1:
            *key = KEY_1;
            return true;

        case SDLK_2:
            *key = KEY_2;
            return true;

        case SDLK_3:
            *key = KEY_3;
            return true;

        case SDLK_4:
            *key = KEY_4;
            return true;

        case SDLK_5:
            *key = KEY_5;
            return true;

        case SDLK_6:
            *key = KEY_6;
            return true;

        case SDLK_7:
            *key = KEY_7;
            return true;

        case SDLK_8:
            *key = KEY_8;
            return true;

        case SDLK_9:
            *key = KEY_9;
            return true;

        case SDLK_ASTERISK:
            *key = KEY_STAR;
            return true;

        case SDLK_ESCAPE:
            *key = KEY_ESC;
            return true;

        case SDLK_LEFT:
            *key = KEY_LEFT;
            return true;

        case SDLK_RIGHT:
            *key = KEY_RIGHT;
            return true;

        case SDLK_RETURN:
            *key = KEY_ENTER;
            return true;

        case SDLK_HASH:
            *key = KEY_HASH;
            return true;

        case SDLK_n:
            *key = KEY_F1;
            return true;

        case SDLK_F2:
            *key = KEY_F2;
            return true;

        case SDLK_F3:
            *key = KEY_F3;
            return true;

        case SDLK_m:
            *key = KEY_MONI;
            return true;

        case SDLK_PAGEUP:
            *key = KNOB_LEFT;
            return true;

        case SDLK_PAGEDOWN:
            *key = KNOB_RIGHT;
            return true;

        case SDLK_UP:
            *key = KEY_UP;
            return true;

        case SDLK_DOWN:
            *key = KEY_DOWN;
            return true;

        default:
            return false;
    }
}

static int screenshot_display(const char *filename)
{
    /*
     * https://stackoverflow.com/a/48176678
     * user1902824
     * modified to keep renderer and display texture references in the body
     * rather than as a parameter
     */
    SDL_Renderer *ren = renderer;
    SDL_Texture *tex = displayTexture;
    int err = 0;

    SDL_Texture *ren_tex;
    SDL_Surface *surf;
    int st;
    int w;
    int h;
    int format;
    void *pixels;

    pixels = NULL;
    surf = NULL;
    ren_tex = NULL;
    format = SDL_PIXELFORMAT_RGBA32;

    /* Get information about texture we want to save */
    st = SDL_QueryTexture(tex, NULL, NULL, &w, &h);

    if (st != 0) {
        SDL_Log("Failed querying texture: %s\n", SDL_GetError());
        err++;
        goto cleanup;
    }

    /* The frame may be smaller than the texture it is in. */
    const SDL_Rect frame = { 0, 0, __atomic_load_n(&frameW, __ATOMIC_ACQUIRE),
                             __atomic_load_n(&frameH, __ATOMIC_ACQUIRE) };
    if (frame.w < w)
        w = frame.w;
    if (frame.h < h)
        h = frame.h;

    ren_tex = SDL_CreateTexture(ren, format, SDL_TEXTUREACCESS_TARGET, w, h);

    if (!ren_tex) {
        SDL_Log("Failed creating render texture: %s\n", SDL_GetError());
        err++;
        goto cleanup;
    }

    /*
     * Initialize our canvas, then copy texture to a target whose pixel data we
     * can access
     */
    st = SDL_SetRenderTarget(ren, ren_tex);

    if (st != 0) {
        SDL_Log("Failed setting render target: %s\n", SDL_GetError());
        err++;
        goto cleanup;
    }

    SDL_SetRenderDrawColor(ren, 0x00, 0x00, 0x00, 0x00);
    SDL_RenderClear(ren);
    st = SDL_RenderCopy(ren, tex, &frame, NULL);

    if (st != 0) {
        SDL_Log("Failed copying texture data: %s\n", SDL_GetError());
        err++;
        goto cleanup;
    }

    /* Create buffer to hold texture data and load it */
    pixels = malloc(w * h * SDL_BYTESPERPIXEL(format));

    if (!pixels) {
        SDL_Log("Failed allocating memory\n");
        err++;
        goto cleanup;
    }

    st = SDL_RenderReadPixels(ren, NULL, format, pixels,
                              w * SDL_BYTESPERPIXEL(format));
    if (st != 0) {
        SDL_Log("Failed reading pixel data: %s\n", SDL_GetError());
        err++;
        goto cleanup;
    }

    /* Copy pixel data over to surface */
    surf = SDL_CreateRGBSurfaceWithFormatFrom(pixels, w, h,
                                              SDL_BITSPERPIXEL(format),
                                              w * SDL_BYTESPERPIXEL(format),
                                              format);
    if (!surf) {
        SDL_Log("Failed creating new surface: %s\n", SDL_GetError());
        err++;
        goto cleanup;
    }

    /* Save result to an image */
    st = SDL_SaveBMP(surf, filename);

    if (st != 0) {
        SDL_Log("Failed saving image: %s\n", SDL_GetError());
        err++;
        goto cleanup;
    }

    SDL_Log("Saved texture as BMP to \"%s\"\n", filename);

cleanup:
    SDL_FreeSurface(surf);
    free(pixels);
    SDL_DestroyTexture(ren_tex);
    return err;
}

/**
 * \internal
 * Compute the 64-bit FNV-1a hash of a frame in the display texture.
 *
 * @param pixels: frame data, as returned by SDL_LockTexture().
 * @param pitch: length of a texture row in bytes, padding included.
 * @return the hash of the visible part of the frame.
 */
static uint64_t hashFrame(const uint8_t *pixels, int pitch)
{
    const size_t rowSize = (size_t)__atomic_load_n(&frameW, __ATOMIC_ACQUIRE)
                         * sizeof(PIXEL_SIZE);
    const size_t rows = (size_t)__atomic_load_n(&frameH, __ATOMIC_ACQUIRE);
    uint64_t hash = FNV_OFFSET_BASIS;

    for (size_t y = 0; y < rows; y++) {
        const uint8_t *row = pixels + (y * pitch);

        for (size_t i = 0; i < rowSize; i++) {
            hash ^= row[i];
            hash *= FNV_PRIME;
        }
    }

    return hash;
}

/**
 * \internal
 * Work out the size a resizable screen should have in the window, which the
 * UI then lays itself out for. A fixed screen keeps its size.
 */
static void layoutWindow()
{
#ifdef CONFIG_SCREEN_RESIZABLE
    int winW;
    int winH;
    SDL_GetRendererOutputSize(renderer, &winW, &winH);

    int scale = ((winW < winH) ? winW : winH) / SCREEN_SHORT_SIDE;
    if (scale < 1)
        scale = 1;

    int w = winW / scale;
    int h = winH / scale;
    if (w > CONFIG_SCREEN_WIDTH)
        w = CONFIG_SCREEN_WIDTH;
    if (h > CONFIG_SCREEN_HEIGHT)
        h = CONFIG_SCREEN_HEIGHT;

    __atomic_store_n(&screenW, w, __ATOMIC_RELEASE);
    __atomic_store_n(&screenH, h, __ATOMIC_RELEASE);
#endif
}

/**
 * \internal
 * Place the frame last drawn in the window, as large as whole pixels allow:
 * centred across it and at its top, which an on-screen keyboard leaves free.
 *
 * @param src: filled with the part of the display texture the frame is in.
 */
static void placeDisplay(SDL_Rect *src)
{
    int winW;
    int winH;
    SDL_GetRendererOutputSize(renderer, &winW, &winH);

    src->x = 0;
    src->y = 0;
    src->w = __atomic_load_n(&frameW, __ATOMIC_ACQUIRE);
    src->h = __atomic_load_n(&frameH, __ATOMIC_ACQUIRE);

    int scale = winW / src->w;
    if ((winH / src->h) < scale)
        scale = winH / src->h;
    if (scale < 1)
        scale = 1;

    displayRect.w = src->w * scale;
    displayRect.h = src->h * scale;
    displayRect.x = (winW - displayRect.w) / 2;
    displayRect.y = 0;
}

/**
 * \internal
 * Give the window the size asked for with sdlEngine_resizeWindow(), if any.
 */
static void syncWindowSize()
{
    const int w = __atomic_exchange_n(&wantedW, 0, __ATOMIC_ACQ_REL);
    if (w == 0)
        return;

    SDL_SetWindowSize(window, w, __atomic_load_n(&wantedH, __ATOMIC_ACQUIRE));
    layoutWindow();
}

/**
 * \internal
 * Draw the window.
 */
static void present()
{
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0xff);
    SDL_RenderClear(renderer);

    SDL_Rect src;
    placeDisplay(&src);
    SDL_RenderCopy(renderer, displayTexture, &src, &displayRect);
    SDL_RenderPresent(renderer);
}

/**
 * \internal
 * Create the display texture. A streaming texture loses its content with the
 * rendering device, as when an Android phone is rotated, so it is filled with
 * the last frame.
 */
static void createTexture()
{
    if (displayTexture != NULL)
        SDL_DestroyTexture(displayTexture);

    displayTexture =
        SDL_CreateTexture(renderer, PIXEL_FORMAT, SDL_TEXTUREACCESS_STREAMING,
                          CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT);
    SDL_UpdateTexture(displayTexture, NULL, lastFrame,
                      CONFIG_SCREEN_WIDTH * sizeof(PIXEL_SIZE));
    SDL_SetTextureColorMod(displayTexture, state.settings.brightness,
                           state.settings.brightness,
                           state.settings.brightness);
}

/**
 * \internal
 * Queue a typed character for the UI, dropping it when the queue is full.
 *
 * @param c: ASCII character, '\b' or '\n'.
 */
static void putChar(char c)
{
    SDL_LockMutex(textLock);
    const uint8_t next = (uint8_t)((textqWr + 1) % TEXTQ_LEN);
    if (next != textqRd) {
        textq[textqWr] = c;
        textqWr = next;
    }
    SDL_UnlockMutex(textLock);
}

/**
 * \internal
 * Show or hide the text keyboard as the UI last asked.
 */
static void syncTextInput()
{
    const bool wanted = __atomic_load_n(&textWanted, __ATOMIC_ACQUIRE);
    if (wanted == textShown)
        return;

    textShown = wanted;
    if (wanted) {
        SDL_StartTextInput();
        return;
    }

    SDL_StopTextInput();
    SDL_LockMutex(textLock);
    textqRd = textqWr;
    SDL_UnlockMutex(textLock);
}

/**
 * \internal
 * Handle a key press: while the text keyboard is up it types, and only the
 * keys that type nothing still press radio keys.
 *
 * @param sym: SDL key code.
 */
static void handleKeyDown(SDL_Keycode sym)
{
    if (textShown) {
        switch (sym) {
            case SDLK_BACKSPACE:
                putChar('\b');
                return;

            case SDLK_RETURN:
            case SDLK_KP_ENTER:
                putChar('\n');
                return;

            case SDLK_ESCAPE:
            case SDLK_LEFT:
            case SDLK_RIGHT:
            case SDLK_UP:
            case SDLK_DOWN:
                break;

            default:
                return;
        }
    }

    keyboard_t key = 0;
    if (sdk_key_code_to_key(sym, &key))
        sdl_keys |= key;
}

/**
 * \internal
 * Move the pointer over the display.
 *
 * @param x: column, in window pixels.
 * @param y: row, in window pixels.
 * @param press: true when the pointer goes down at that position.
 */
static void pointerAt(int x, int y, bool press)
{
    const SDL_Point p = { x, y };
    if (press && !SDL_PointInRect(&p, &displayRect))
        return;

    const int w = __atomic_load_n(&frameW, __ATOMIC_ACQUIRE);
    const int h = __atomic_load_n(&frameH, __ATOMIC_ACQUIRE);
    int col = ((x - displayRect.x) * w) / displayRect.w;
    int row = ((y - displayRect.y) * h) / displayRect.h;
    if (col < 0)
        col = 0;
    else if (col >= w)
        col = w - 1;
    if (row < 0)
        row = 0;
    else if (row >= h)
        row = h - 1;

    SDL_LockMutex(touchLock);
    if (press) {
        touchDown = true;
        touchLatched = true;
    }
    if (touchDown) {
        touchPos.x = (int16_t)col;
        touchPos.y = (int16_t)row;
    }
    SDL_UnlockMutex(touchLock);
}

/**
 * \internal
 * Handle a mouse event, which a finger on a touch screen makes too: the
 * pointer is the touch panel. A touch also brings back a text keyboard the
 * user dismissed while the UI still asks for it.
 *
 * @param ev: mouse button or motion event.
 */
static void handlePointer(const SDL_Event *ev)
{
    switch (ev->type) {
        case SDL_MOUSEBUTTONDOWN:
            if (textShown && !SDL_IsTextInputActive())
                SDL_StartTextInput();
            pointerAt(ev->button.x, ev->button.y, true);
            break;

        case SDL_MOUSEMOTION:
            pointerAt(ev->motion.x, ev->motion.y, false);
            break;

        case SDL_MOUSEBUTTONUP:
            SDL_LockMutex(touchLock);
            touchDown = false;
            SDL_UnlockMutex(touchLock);
            break;

        default:
            break;
    }
}

static bool set_brightness(uint8_t brightness)
{
#ifdef CONFIG_SCREEN_HOST_BACKLIGHT
    // The host owns the backlight: the picture is always at full level
    brightness = 255;
#endif

    /*
     * When this texture is rendered, during the copy operation each source
     * color channel is modulated by the appropriate color value according to
     * the following formula:
     * srcC = srcC * (color / 255)
     *
     * Color modulation is not always supported by the renderer;
     * it will return -1 if color modulation is not supported.
     */
    int colMod = SDL_SetTextureColorMod(displayTexture, brightness, brightness,
                                        brightness);

    present();

    return colMod == 0;
}

void sdlEngine_init()
{
    // Set audio stream name hints before any SDL subsystem init so they take
    // effect when the first audio device is opened. SDL_HINT_APP_NAME works on
    // macOS (Core Audio); the DEVICE hints are Linux-specific but harmless.
    SDL_SetHint(SDL_HINT_APP_NAME, "OpenRTX");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_APP_NAME, "OpenRTX");
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_STREAM_ROLE, "Communications");

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_AUDIO) < 0) {
        printf("SDL video init error!!\n");
        exit(1);
    }

    // Register SDL custom events to handle screenshot requests and backlight
    SDL_Screenshot_Event = SDL_RegisterEvents(2);
    SDL_Backlight_Event = SDL_Screenshot_Event + 1;

    // Never destroyed: other threads may still use it while the process ends
    frameLock = SDL_CreateMutex();
    touchLock = SDL_CreateMutex();
    textLock = SDL_CreateMutex();
    if ((frameLock == NULL) || (touchLock == NULL) || (textLock == NULL)) {
        printf("SDL mutex creation error: %s\n", SDL_GetError());
        exit(1);
    }

    chan_init(&fb_sync);

    window = SDL_CreateWindow("OpenRTX", SDL_WINDOWPOS_UNDEFINED,
                              SDL_WINDOWPOS_UNDEFINED,
                              SCREEN_START_W * WINDOW_SCALE,
                              SCREEN_START_H * WINDOW_SCALE,
                              SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);

#ifdef __EMSCRIPTEN__
    // main() runs on a worker (PROXY_TO_PTHREAD) which has no WebGL context, so
    // use the software renderer, which presents through the proxied 2D canvas.
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
#else
    renderer = SDL_CreateRenderer(window, -1, 0);
#endif
    layoutWindow();
    createTexture();
    SDL_RenderClear(renderer);

    // SDL starts with text input on where there is a physical keyboard
    SDL_StopTextInput();

    // Setting brightness also triggers a render
    set_brightness(state.settings.brightness);
}

/*
 * SDL main loop. Due to macOS restrictions, this must run on the Main Thread.
 */
void sdlEngine_run()
{
    ready = true;

    SDL_Event ev = { 0 };

    while (!emulator_state.powerOff) {
        keyboard_t key = 0;

#ifdef __EMSCRIPTEN__
        // Yield so the browser can deliver the DOM events proxied to this
        // worker; without it SDL never sees a keypress.
        SDL_Delay(1);
#endif
        syncTextInput();
        syncWindowSize();

        if (SDL_PollEvent(&ev) == 1) {
            switch (ev.type) {
                case SDL_QUIT:
                    emulator_state.powerOff = true;
                    break;

                case SDL_KEYDOWN:
                    handleKeyDown(ev.key.keysym.sym);
                    break;

                case SDL_KEYUP:
                    if (sdk_key_code_to_key(ev.key.keysym.sym, &key)) {
                        sdl_keys &= ~key;
                    }
                    break;

                case SDL_TEXTINPUT:
                    // Only ASCII: the UI text is ASCII
                    for (size_t i = 0; textShown && (ev.text.text[i] != '\0');
                         i++) {
                        if ((ev.text.text[i] & 0x80) == 0)
                            putChar(ev.text.text[i]);
                    }
                    break;

                case SDL_RENDER_DEVICE_RESET:
                    createTexture();
                    layoutWindow();
                    present();
                    break;

                case SDL_RENDER_TARGETS_RESET:
                    layoutWindow();
                    present();
                    break;

                case SDL_MOUSEBUTTONDOWN:
                case SDL_MOUSEMOTION:
                case SDL_MOUSEBUTTONUP:
                    handlePointer(&ev);
                    break;

                case SDL_WINDOWEVENT:
                    if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                        layoutWindow();
                        present();
                    }
                    break;
            }

            if (ev.type == SDL_Screenshot_Event) {
                char *filename = (char *)ev.user.data1;
                int err = screenshot_display(filename);
                free(ev.user.data1);

                // A synchronous request is waiting for its outcome
                if (ev.user.code != 0) {
                    __atomic_store_n(&screenshotResult, (err == 0) ? 0 : -EIO,
                                     __ATOMIC_RELAXED);
                    __atomic_store_n(&screenshotDoneId, ev.user.code,
                                     __ATOMIC_RELEASE);
                }
            } else if (ev.type == SDL_Backlight_Event) {
                set_brightness(*((uint8_t *)ev.user.data1));
                free(ev.user.data1);
            }
        }

        // we update the window only if there is a something ready to render:
        // a frame the display driver waits to hand over, or bands it was given
        // short of a whole frame
        const bool frame = chan_can_send(&fb_sync);
        if (frame || sdlDisplay_bandsPending()) {
            PIXEL_SIZE *pixels;
            int pitch = 0;

            if (SDL_LockTexture(displayTexture, NULL, (void **)&pixels, &pitch)
                < 0) {
                SDL_Log("SDL_lock failed: %s", SDL_GetError());
            }

            if (frame) {
                chan_send(&fb_sync, pixels);
                chan_recv(&fb_sync, NULL);
            } else {
                sdlDisplay_takeBands(pixels);
            }

            for (size_t y = 0; y < CONFIG_SCREEN_HEIGHT; y++) {
                memcpy(&lastFrame[y * CONFIG_SCREEN_WIDTH],
                       ((const uint8_t *)pixels) + (y * pitch),
                       CONFIG_SCREEN_WIDTH * sizeof(PIXEL_SIZE));
            }

            uint64_t hash = hashFrame((const uint8_t *)pixels, pitch);
            SDL_LockMutex(frameLock);
            frameHash = hash;
            frameCount++;
            SDL_UnlockMutex(frameLock);

            SDL_UnlockTexture(displayTexture);
            present();
        }
    }

    printf("Terminating SDL display emulator, goodbye!\n");

    SDL_DestroyTexture(displayTexture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
}

int sdlEngine_waitScreenshot(int32_t id, uint32_t timeout)
{
    /*
     * Poll instead of waiting on a semaphore with a timeout: such waits have
     * a wall clock deadline, which expires early when the emulator runs with
     * the wall clock frozen, for example under faketime.
     */
    for (uint32_t waited = 0; waited < timeout; waited++) {
        if (__atomic_load_n(&screenshotDoneId, __ATOMIC_ACQUIRE) == id) {
            return __atomic_load_n(&screenshotResult, __ATOMIC_RELAXED);
        }

        SDL_Delay(1);
    }

    return -ETIMEDOUT;
}

uint64_t sdlEngine_getFrameHash(uint32_t *count)
{
    SDL_LockMutex(frameLock);
    uint64_t hash = frameHash;
    *count = frameCount;
    SDL_UnlockMutex(frameLock);

    return hash;
}

bool sdlEngine_ready()
{
    /*
     * bool is an atomic data type for x86 and it can be returned safely without
     * incurring in data races between threads.
     */
    return ready;
}

keyboard_t sdlEngine_getKeys()
{
    /*
     * keyboard_t is an atomic data type for x86 and it can be returned safely
     * without incurring in data races between threads.
     */
    return sdl_keys;
}

bool sdlEngine_getTouch(struct touchPoint *point)
{
    SDL_LockMutex(touchLock);
    const bool touched = touchDown || touchLatched;
    touchLatched = false;
    *point = touchPos;
    SDL_UnlockMutex(touchLock);

    return touched;
}

void sdlEngine_showTextInput(bool show)
{
    __atomic_store_n(&textWanted, show, __ATOMIC_RELEASE);
}

char sdlEngine_getChar()
{
    char c = '\0';

    SDL_LockMutex(textLock);
    if (textqRd != textqWr) {
        c = textq[textqRd];
        textqRd = (uint8_t)((textqRd + 1) % TEXTQ_LEN);
    }
    SDL_UnlockMutex(textLock);

    return c;
}

void sdlEngine_getScreenSize(uint16_t *width, uint16_t *height)
{
    *width = (uint16_t)__atomic_load_n(&screenW, __ATOMIC_ACQUIRE);
    *height = (uint16_t)__atomic_load_n(&screenH, __ATOMIC_ACQUIRE);
}

void sdlEngine_setFrameSize(uint16_t width, uint16_t height)
{
    __atomic_store_n(&frameW, (int)width, __ATOMIC_RELEASE);
    __atomic_store_n(&frameH, (int)height, __ATOMIC_RELEASE);
}

void sdlEngine_resizeWindow(uint16_t width, uint16_t height)
{
    __atomic_store_n(&wantedH, (int)height, __ATOMIC_RELEASE);
    __atomic_store_n(&wantedW, (int)width, __ATOMIC_RELEASE);
}

void sdlEngine_cancelTouch()
{
    SDL_LockMutex(touchLock);
    if (touchDown || touchLatched)
        touchCancelled = true;
    touchDown = false;
    touchLatched = false;
    SDL_UnlockMutex(touchLock);
}

bool sdlEngine_touchCancelled()
{
    SDL_LockMutex(touchLock);
    const bool cancelled = touchCancelled;
    touchCancelled = false;
    SDL_UnlockMutex(touchLock);

    return cancelled;
}
