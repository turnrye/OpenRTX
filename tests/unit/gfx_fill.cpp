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
#include "render/DrawCtx.hpp"
#include "style/Theme.hpp"

/*
 * Rectangles are filled a row at a time and circles skip the pixels clearly
 * inside or outside them: the screen must come out as drawing each pixel
 * with gfx_setPixel() made it. The test is built for an RGB565 framebuffer,
 * RGB565 bands and a monochrome framebuffer, and draws random shapes in
 * random colours and clips over a random background both ways.
 */

using namespace ortxui;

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

/** The colour the next shape drawn through DrawCtx is in. */
static color_t shapeColor;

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

/** Theme stub: every role is the colour the test picked. */
color_t ortxui::themeColor(Sem role)
{
    (void)role;
    return shapeColor;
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

/** The disc or ring as DrawCtx drew it, a square root per pixel. */
static void refCircle(const Rect &clip, Point c, uint16_t r, color_t col,
                      bool fill)
{
    const float rf = static_cast<float>(r);
    const int R = static_cast<int>(r) + 1;
    for (int dy = -R; dy <= R; dy++) {
        for (int dx = -R; dx <= R; dx++) {
            const int x = c.x + dx;
            const int y = c.y + dy;
            if ((x < clip.x) || (x > clip.right()) || (y < clip.y)
                || (y > clip.bottom()))
                continue;
            const float dist = std::sqrt(static_cast<float>(dx * dx + dy * dy));
            const float cov = fill ? (rf + 0.5f - dist) :
                                     (1.0f - std::fabs(dist - rf));
            if (cov <= 0.0f)
                continue;
            color_t p = col;
            p.alpha = static_cast<uint8_t>(col.alpha * std::min(cov, 1.0f));
            gfx_setPixel({ static_cast<int16_t>(x), static_cast<int16_t>(y) },
                         p);
        }
    }
}

/** The rounded rectangle as DrawCtx drew it: bands, then four whole discs. */
static void refRoundRect(const Rect &clip, const Rect &box, uint16_t radius,
                         color_t col)
{
    uint16_t rr = std::min<uint16_t>(radius, std::min(box.w / 2, box.h / 2));
    if (rr == 0) {
        refRect({ box.x, box.y }, box.w, box.h, col, true);
        return;
    }

    const int16_t x0 = box.x;
    const int16_t y0 = box.y;
    const int16_t x1 = static_cast<int16_t>(box.x + box.w - 1);
    const int16_t y1 = static_cast<int16_t>(box.y + box.h - 1);
    refRect({ static_cast<int16_t>(x0 + rr), y0 },
            static_cast<uint16_t>(box.w - 2 * rr), box.h, col, true);
    refRect({ x0, static_cast<int16_t>(y0 + rr) }, rr,
            static_cast<uint16_t>(box.h - 2 * rr), col, true);
    refRect({ static_cast<int16_t>(x1 - rr + 1),
              static_cast<int16_t>(y0 + rr) },
            rr, static_cast<uint16_t>(box.h - 2 * rr), col, true);
    const int16_t cl = static_cast<int16_t>(x0 + rr);
    const int16_t cr = static_cast<int16_t>(x1 - rr);
    const int16_t ct = static_cast<int16_t>(y0 + rr);
    const int16_t cb = static_cast<int16_t>(y1 - rr);
    refCircle(clip, { cl, ct }, rr, col, true);
    refCircle(clip, { cr, ct }, rr, col, true);
    refCircle(clip, { cl, cb }, rr, col, true);
    refCircle(clip, { cr, cb }, rr, col, true);
}

/**
 * Draw a random scene: a background, then rectangles and circles.
 *
 * @param fast: draw with gfx_drawRect() and DrawCtx, else the reference.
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
        const Rect clip = { static_cast<int16_t>(pick(0, W - 1)),
                            static_cast<int16_t>(pick(0, H - 1)),
                            static_cast<uint16_t>(pick(1, W)),
                            static_cast<uint16_t>(pick(1, H)) };
        const Rect cl = intersect(clip, { 0, 0, W, H });
        const color_t col = colour();
        const int kind = pick(0, 4);
        const int16_t x = static_cast<int16_t>(pick(-20, W + 5));
        const int16_t y = static_cast<int16_t>(pick(-20, H + 5));

        DrawCtx d(cl);
        if (kind < 2) {
            const uint16_t w = static_cast<uint16_t>(pick(0, W));
            const uint16_t h = static_cast<uint16_t>(pick(0, H / 2));
            if (fast)
                gfx_drawRect({ x, y }, w, h, col, kind == 0);
            else
                refRect({ x, y }, w, h, col, kind == 0);
        } else if (kind == 4) {
            /* Narrow and wide boxes: a corner circle reaches another corner
             * in the first */
            const Rect box = { x, y, static_cast<uint16_t>(pick(1, 120)),
                               static_cast<uint16_t>(pick(1, 60)) };
            const uint16_t r = static_cast<uint16_t>(pick(0, 20));
            shapeColor = col;
            if (fast)
                d.fillRoundRect(box, r, Sem::Primary);
            else
                refRoundRect(cl, box, r, col);
        } else {
            const uint16_t r = static_cast<uint16_t>(pick(0, 30));
            shapeColor = col;
            if (fast && (kind == 2))
                d.fillCircle({ x, y }, r, Sem::Primary);
            else if (fast)
                d.drawCircle({ x, y }, r, Sem::Primary);
            else
                refCircle(cl, { x, y }, r, col, kind == 2);
        }
    }
    gfx_resetClipRect();
}

/**
 * Draw every small circle, filled and as a ring, in opaque, translucent and
 * clear white and black, over a checkerboard: radii 0 and 1 are the corner
 * cases of the spans.
 *
 * @param fast: draw with DrawCtx, else the reference.
 */
static void smallCircles(bool fast)
{
    static constexpr uint8_t ALPHAS[] = { 255, 200, 128, 127, 0 };
    static constexpr int16_t STEP = 16;

    gfx_resetClipRect();
    for (int16_t y = 0; y < H; y++) {
        for (int16_t x = 0; x < W; x++) {
            const uint8_t v = static_cast<uint8_t>(((x ^ y) & 1) * 255);
            gfx_setPixel({ x, y }, { v, v, v, 255 });
        }
    }

    const Rect all = { 0, 0, W, H };
    DrawCtx d(all);
    int16_t x = STEP / 2;
    int16_t y = STEP / 2;
    /* Down then up: a table kept for one radius must not serve the next */
    for (int i = 0; i <= 13; i++) {
        const uint16_t r = static_cast<uint16_t>((i <= 6) ? 6 - i : i - 7);
        for (const uint8_t a : ALPHAS) {
            for (int kind = 0; kind < 4; kind++) {
                const uint8_t v = (kind < 2) ? 255 : 0;
                const color_t col = { v, v, v, a };
                const bool fill = ((kind & 1) == 0);
                shapeColor = col;
                if (!fast)
                    refCircle(all, { x, y }, r, col, fill);
                else if (fill)
                    d.fillCircle({ x, y }, r, Sem::Primary);
                else
                    d.drawCircle({ x, y }, r, Sem::Primary);

                x = static_cast<int16_t>(x + STEP);
                if (x >= W) {
                    x = STEP / 2;
                    y = static_cast<int16_t>(y + STEP);
                }
                /* Off the bottom: again from the top, half a step over */
                if (y >= H) {
                    x = STEP;
                    y = STEP / 2 + 3;
                }
            }
        }
    }
}

/**
 * Draw rings of every radius to 30 around two centres, opaque and
 * translucent: radii one apart share squared distances on their edges, so a
 * table kept for one must serve only its own.
 *
 * @param fast: draw with DrawCtx, else the reference.
 */
static void concentric(bool fast)
{
    const Rect all = { 0, 0, W, H };
    DrawCtx d(all);
    const Point centres[] = { { W / 4, H / 2 }, { (3 * W) / 4, H / 2 } };
    for (int side = 0; side < 2; side++) {
        const color_t col = { 255, 255, 255,
                              static_cast<uint8_t>(side ? 200 : 255) };
        shapeColor = col;
        for (uint16_t r = 0; r <= 30; r += 2) {
            const uint16_t rr = static_cast<uint16_t>(30 - r);
            if (!fast) {
                refCircle(all, centres[side], rr, col, false);
            } else {
                d.drawCircle(centres[side], rr, Sem::Primary);
            }
        }
        shapeColor = { 0, 0, 0, col.alpha };
        for (uint16_t r = 1; r <= 29; r += 2) {
            const uint16_t rr = static_cast<uint16_t>(30 - r);
            if (!fast)
                refCircle(all, centres[side], rr, shapeColor, false);
            else
                d.drawCircle(centres[side], rr, Sem::Primary);
        }
    }
}

/**
 * Draw rounded rectangles of every small size and radius, opaque and
 * translucent: whether a corner circle reaches another corner decides how
 * they are drawn.
 *
 * @param fast: draw with DrawCtx, else the reference.
 */
static void smallRoundRects(bool fast)
{
    gfx_resetClipRect();
    for (int16_t y = 0; y < H; y++) {
        for (int16_t x = 0; x < W; x++) {
            const uint8_t v = static_cast<uint8_t>(((x ^ y) & 1) * 255);
            gfx_setPixel({ x, y }, { v, v, v, 255 });
        }
    }

    const Rect all = { 0, 0, W, H };
    DrawCtx d(all);
    int16_t x = 1;
    int16_t y = 1;
    for (const uint8_t a : { 255, 200 }) {
        for (uint16_t r = 1; r <= 4; r++) {
            for (uint16_t w = 1; w <= 14; w++) {
                const uint16_t h = static_cast<uint16_t>(3 + (w * 7) % 12);
                const color_t col = { 255, 255, 255, a };
                const Rect box = { x, y, w, h };
                shapeColor = col;
                if (fast)
                    d.fillRoundRect(box, r, Sem::Primary);
                else
                    refRoundRect(all, box, r, col);

                x = static_cast<int16_t>(x + w + 2);
                if (x > W - 16) {
                    x = 1;
                    y = static_cast<int16_t>(y + 16);
                }
            }
        }
    }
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

TEST_CASE("Small circles draw the pixels a pixel at a time drew", "[gfx][fill]")
{
    REQUIRE(differences(smallCircles) == 0);
}

TEST_CASE("Rings of every radius draw the pixels a pixel at a time drew",
          "[gfx][fill]")
{
    REQUIRE(differences(concentric) == 0);
}

TEST_CASE("Small rounded rectangles draw the pixels a pixel at a time drew",
          "[gfx][fill]")
{
    REQUIRE(differences(smallRoundRects) == 0);
}
