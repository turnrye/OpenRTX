/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>

extern "C" {
#include "core/graphics.h"
#include "interfaces/display.h"
}

/*
 * Rectangles are filled a row at a time: the screen must come out as drawing
 * each pixel with gfx_setPixel() made it. The test is built for an RGB565
 * framebuffer, RGB565 bands and a monochrome framebuffer, and draws random
 * rectangles in random colours and clips over a random background both ways.
 */

static constexpr int16_t W = CONFIG_SCREEN_WIDTH;  ///< Screen width
static constexpr int16_t H = CONFIG_SCREEN_HEIGHT; ///< Screen height

#ifdef CONFIG_PIX_FMT_BW
static constexpr size_t SCREEN_BYTES = ((W * H) / 8) + 1;
#else
static constexpr size_t SCREEN_BYTES = W * H * 2;
#endif

static constexpr uint32_t SEED = 5100;  ///< Of the random scene
static constexpr unsigned SHAPES = 300; ///< Shapes in a scene

/** The screen as the display was sent it. */
static uint8_t screen[SCREEN_BYTES];

void display_init()
{
}

void display_terminate()
{
}

void display_renderRows(uint8_t startRow, uint8_t endRow, void *fb)
{
    (void)startRow;
    (void)endRow;
    memcpy(screen, fb, SCREEN_BYTES);
}

void display_render(void *fb)
{
    memcpy(screen, fb, SCREEN_BYTES);
}

void display_renderBand(uint16_t startRow, uint16_t endRow, void *band)
{
    memcpy(&screen[startRow * W * 2], band, (endRow - startRow) * W * 2);
}

void display_setContrast(uint8_t contrast)
{
    (void)contrast;
}

void display_setBacklightLevel(uint8_t level)
{
    (void)level;
}

/** The rectangle as gfx_drawRect() drew it a pixel at a time. */
static void refRect(point_t start, uint16_t width, uint16_t height,
                    color_t color, bool fill)
{
    if ((width == 0) || (height == 0))
        return;
    uint16_t x_max = start.x + width - 1;
    uint16_t y_max = start.y + height - 1;
    if (x_max > (W - 1))
        x_max = W - 1;
    if (y_max > (H - 1))
        y_max = H - 1;

    for (int16_t y = std::max<int16_t>(start.y, 0); y <= (int16_t)y_max; y++) {
        for (int16_t x = std::max<int16_t>(start.x, 0); x <= (int16_t)x_max;
             x++) {
            const bool perimeter = (y == start.y) || (y == y_max)
                                || (x == start.x) || (x == x_max);
            if (fill || perimeter)
                gfx_setPixel({ x, y }, color);
        }
    }
}

/**
 * Draw a random scene: a background, then rectangles.
 *
 * @param fast: draw with gfx_drawRect(), else the reference.
 */
static void scene(bool fast)
{
    std::mt19937 rng(SEED);
    auto pick = [&rng](int lo, int hi) {
        return std::uniform_int_distribution<int>(lo, hi)(rng);
    };
    /* Half of them black, the only colour a monochrome screen draws clear */
    auto colour = [&]() {
        static constexpr uint8_t ALPHAS[] = { 255, 255, 200, 128, 127, 60, 0 };
        const bool black = (pick(0, 1) == 0);
        return color_t{ static_cast<uint8_t>(black ? 0 : pick(0, 255)),
                        static_cast<uint8_t>(black ? 0 : pick(0, 255)),
                        static_cast<uint8_t>(black ? 0 : pick(1, 255)),
                        ALPHAS[pick(0, 6)] };
    };

    gfx_resetClipRect();
    for (int16_t y = 0; y < H; y++) {
        for (int16_t x = 0; x < W; x++) {
            const uint8_t v = static_cast<uint8_t>(pick(0, 1) * 255);
            gfx_setPixel({ x, y }, { v, v, static_cast<uint8_t>(x & v), 255 });
        }
    }

    for (unsigned i = 0; i < SHAPES; i++) {
        const int16_t cx = static_cast<int16_t>(pick(0, W - 1));
        const int16_t cy = static_cast<int16_t>(pick(0, H - 1));
        const uint16_t cw = static_cast<uint16_t>(std::min(pick(1, W), W - cx));
        const uint16_t ch = static_cast<uint16_t>(std::min(pick(1, H), H - cy));
        const color_t col = colour();
        const bool fill = (pick(0, 1) == 0);
        const int16_t x = static_cast<int16_t>(pick(-20, W + 5));
        const int16_t y = static_cast<int16_t>(pick(-20, H + 5));
        const uint16_t w = static_cast<uint16_t>(pick(0, W));
        const uint16_t h = static_cast<uint16_t>(pick(0, H / 2));

        gfx_setClipRect(cx, cy, cw, ch);
        if (fast)
            gfx_drawRect({ x, y }, w, h, col, fill);
        else
            refRect({ x, y }, w, h, col, fill);
    }
    gfx_resetClipRect();
}

/**
 * Draw a scene on the whole screen and get what the display was sent.
 *
 * @param draw: draws the scene, with the row fills or a pixel at a time.
 * @param fast: which of the two.
 * @param out: the screen.
 */
static void drawScreen(void (*draw)(bool), bool fast, uint8_t *out)
{
    memset(screen, 0xAA, sizeof(screen));
    for (uint16_t y = 0; y < H; y += GFX_BAND_ROWS) {
        gfx_beginBand(y);
        gfx_resetClipRect();
        gfx_clearScreen();
        draw(fast);
        gfx_render();
    }
    memcpy(out, screen, sizeof(screen));
}

/**
 * Count the bytes of the screen a scene draws differently both ways.
 *
 * @param draw: draws the scene.
 * @return the bytes that differ.
 */
static size_t differences(void (*draw)(bool))
{
    static uint8_t fast[SCREEN_BYTES];
    static uint8_t ref[SCREEN_BYTES];

    gfx_init();
    drawScreen(draw, true, fast);
    drawScreen(draw, false, ref);
    gfx_terminate();

    size_t diff = 0;
    for (size_t i = 0; i < SCREEN_BYTES; i++)
        diff += (fast[i] != ref[i]) ? 1 : 0;
    return diff;
}

TEST_CASE("Row fills draw the pixels a pixel at a time drew", "[gfx][fill]")
{
    REQUIRE(differences(scene) == 0);
}
