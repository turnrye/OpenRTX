/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * This source file provides an  implementation for the graphics.h interface
 * It is suitable for both color, grayscale and B/W display
 */

#include "interfaces/display.h"
#include "hwconfig.h"
#include "core/graphics.h"
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>

#include "fonts/lv_font_bin.h"

/* Pixel type and size of the framebuffer, or of the band on targets drawing
 * in bands, for each pixel format. */
#if defined(CONFIG_PIX_FMT_RGB565)
#define PIXEL_T rgb565_t
#define FB_SIZE (GFX_BAND_ROWS * CONFIG_SCREEN_WIDTH)
#elif defined(CONFIG_PIX_FMT_BW)
#define PIXEL_T uint8_t
#define FB_SIZE (((CONFIG_SCREEN_HEIGHT * CONFIG_SCREEN_WIDTH) / 8) + 1)
#endif

/*
 * Fonts are LVGL binary blobs embedded by fontData.c, one per fontSize_t,
 * decoded on demand by fonts/lv_font_bin.c.
 */
#define DECL_FONT_BLOB(pt)                      \
    extern const uint8_t _font_##pt##_start[];  \
    extern const uint8_t _font_##pt##_end[];    \
    extern const uint8_t _icons_##pt##_start[]; \
    extern const uint8_t _icons_##pt##_end[]
DECL_FONT_BLOB(5);
DECL_FONT_BLOB(6);
DECL_FONT_BLOB(8);
DECL_FONT_BLOB(9);
DECL_FONT_BLOB(10);
DECL_FONT_BLOB(12);
DECL_FONT_BLOB(16);

#ifdef CONFIG_FONT_AA
/* Colour targets also embed the crisp text set, selected at run time;
 * monochrome targets ship only that set. */
#define DECL_FONT_CRISP_BLOB(pt)                     \
    extern const uint8_t _font_crisp_##pt##_start[]; \
    extern const uint8_t _font_crisp_##pt##_end[]
DECL_FONT_CRISP_BLOB(5);
DECL_FONT_CRISP_BLOB(6);
DECL_FONT_CRISP_BLOB(8);
DECL_FONT_CRISP_BLOB(9);
DECL_FONT_CRISP_BLOB(10);
DECL_FONT_CRISP_BLOB(12);
DECL_FONT_CRISP_BLOB(16);
#endif

/** Bounds of an embedded font. */
struct fontBlob {
    const uint8_t *start; ///< First byte
    const uint8_t *end;   ///< Byte after the last
};

/** Text font blobs, in fontSize_t order. */
static const struct fontBlob fontBlobs[FONT_SIZE_NUM] = {
    { _font_5_start, _font_5_end },   // FONT_SIZE_5PT
    { _font_6_start, _font_6_end },   // FONT_SIZE_6PT
    { _font_8_start, _font_8_end },   // FONT_SIZE_8PT
    { _font_9_start, _font_9_end },   // FONT_SIZE_9PT
    { _font_10_start, _font_10_end }, // FONT_SIZE_10PT
    { _font_12_start, _font_12_end }, // FONT_SIZE_12PT
    { _font_16_start, _font_16_end }, // FONT_SIZE_16PT
};

/** Icon font blobs, parallel to fontBlobs: the fallback of each text font. */
static const struct fontBlob iconBlobs[FONT_SIZE_NUM] = {
    { _icons_5_start, _icons_5_end },   // FONT_SIZE_5PT
    { _icons_6_start, _icons_6_end },   // FONT_SIZE_6PT
    { _icons_8_start, _icons_8_end },   // FONT_SIZE_8PT
    { _icons_9_start, _icons_9_end },   // FONT_SIZE_9PT
    { _icons_10_start, _icons_10_end }, // FONT_SIZE_10PT
    { _icons_12_start, _icons_12_end }, // FONT_SIZE_12PT
    { _icons_16_start, _icons_16_end }, // FONT_SIZE_16PT
};

#ifdef CONFIG_FONT_AA
/** Crisp text font blobs, parallel to fontBlobs. */
static const struct fontBlob crispFontBlobs[FONT_SIZE_NUM] = {
    { _font_crisp_5_start, _font_crisp_5_end },   // FONT_SIZE_5PT
    { _font_crisp_6_start, _font_crisp_6_end },   // FONT_SIZE_6PT
    { _font_crisp_8_start, _font_crisp_8_end },   // FONT_SIZE_8PT
    { _font_crisp_9_start, _font_crisp_9_end },   // FONT_SIZE_9PT
    { _font_crisp_10_start, _font_crisp_10_end }, // FONT_SIZE_10PT
    { _font_crisp_12_start, _font_crisp_12_end }, // FONT_SIZE_12PT
    { _font_crisp_16_start, _font_crisp_16_end }, // FONT_SIZE_16PT
};
#endif

/**
 * Font sets the target has. Monochrome targets ship only the crisp set, so
 * there it is the text set and gets no slot of its own.
 */
enum fontSlot {
    FONT_SLOT_TEXT = 0, ///< Text fonts
#ifdef CONFIG_FONT_AA
    FONT_SLOT_CRISP,    ///< Crisp text fonts
#endif
    FONT_SLOT_ICONS,    ///< Icon fonts
    FONT_SLOT_NUM,      ///< Number of slots
};

/** Built-in blobs of each font slot, the default source of every font. */
static const struct fontBlob *const builtinBlobs[FONT_SLOT_NUM] = {
    fontBlobs,      // FONT_SLOT_TEXT
#ifdef CONFIG_FONT_AA
    crispFontBlobs, // FONT_SLOT_CRISP
#endif
    iconBlobs,      // FONT_SLOT_ICONS
};

/**
 * Fonts installed with gfx_setFontSource(), a NULL start meaning built-in;
 * allocated on the first install, so firmware installing none pays nothing.
 */
static struct fontBlob (*fontSources)[FONT_SIZE_NUM] = NULL;

/** What a decoded font is used for. */
enum fontRole {
    FONT_ROLE_TEXT = 0, ///< Drawing text
    FONT_ROLE_ICONS,    ///< Icon fallback of the text font
    FONT_ROLE_NUM,      ///< Number of roles
};

/**
 * Decoded font of each role, for the slot and size last asked for. Decoding
 * is a header parse, so sizes share one font per role instead of one each.
 */
static struct lvFont roleFonts[FONT_ROLE_NUM];

/** Slot and size each role holds, 1 + slot * FONT_SIZE_NUM + size; 0: none. */
static uint8_t roleFontKeys[FONT_ROLE_NUM];

/** Text is drawn with the crisp set, as set by gfx_setFontCrisp(). */
static bool useCrispFont = false;

/**
 * Decode a font from its blob.
 *
 * @param font: font to initialise.
 * @param blob: blob to decode.
 */
static void decode_blob(struct lvFont *font, const struct fontBlob *blob)
{
    lvFont_init(font, blob->start, (uint32_t)(blob->end - blob->start));
}

/**
 * Get the slot holding a font set.
 *
 * @param set: font set.
 * @return the slot.
 */
static enum fontSlot font_slot(enum fontSet set)
{
    switch (set) {
#ifdef CONFIG_FONT_AA
        case FONT_SET_CRISP:
            return FONT_SLOT_CRISP;
#endif
        case FONT_SET_ICONS:
            return FONT_SLOT_ICONS;
        default:
            return FONT_SLOT_TEXT;
    }
}

/**
 * Get a font, decoding it unless its role already holds it: from its
 * installed source, or from the built-in blob if there is none or it is not
 * a valid font. The font stays valid until its role is asked for another.
 *
 * @param set: font set.
 * @param size: font size.
 * @return the font, possibly invalid if the built-in blob is.
 */
static struct lvFont *load_font(enum fontSet set, fontSize_t size)
{
    const enum fontSlot slot = font_slot(set);
    const enum fontRole role = (slot == FONT_SLOT_ICONS) ? FONT_ROLE_ICONS :
                                                           FONT_ROLE_TEXT;
    const uint8_t key = (uint8_t)(1 + slot * FONT_SIZE_NUM + size);
    struct lvFont *font = &roleFonts[role];

    if (roleFontKeys[role] != key) {
        const bool installed = (fontSources != NULL)
                            && (fontSources[slot][size].start != NULL);
        if (installed)
            decode_blob(font, &fontSources[slot][size]);
        if (!installed || !font->valid)
            decode_blob(font, &builtinBlobs[slot][size]);
        roleFontKeys[role] = key;
    }

    return font;
}

/**
 * Get the text font for a size, with the same-size icon font as its
 * fallback so app glyphs (e.g. the M17 logo) resolve. Uses the crisp set
 * when selected with gfx_setFontCrisp(); a bad size gets the smallest font.
 *
 * @param size: font size.
 * @return the font.
 */
static const struct lvFont *get_font(fontSize_t size)
{
    if ((unsigned)size >= FONT_SIZE_NUM)
        size = FONT_SIZE_5PT;

    enum fontSet set = FONT_SET_TEXT;
#ifdef CONFIG_FONT_AA
    // Monochrome targets ship only the crisp set, the text font there
    if (useCrispFont)
        set = FONT_SET_CRISP;
#endif
    struct lvFont *font = load_font(set, size);
    struct lvFont *icons = load_font(FONT_SET_ICONS, size);
    font->fallback = icons->valid ? icons : NULL;

    return font;
}

void gfx_setFontCrisp(bool on)
{
    useCrispFont = on;
}

bool gfx_setFontSource(enum fontSet set, fontSize_t size, const uint8_t *data,
                       uint32_t len)
{
    if (((unsigned)set >= FONT_SET_NUM) || ((unsigned)size >= FONT_SIZE_NUM))
        return false;

    if (data != NULL) {
        struct lvFont probe;
        if (!lvFont_init(&probe, data, len) || !lvFont_check(&probe))
            return false;
    }

    /* With no table, every font is already the built-in one. */
    if ((fontSources == NULL) && (data == NULL))
        return true;

    if (fontSources == NULL) {
        fontSources = calloc(FONT_SLOT_NUM, sizeof(*fontSources));
        if (fontSources == NULL)
            return false;
    }

    const enum fontSlot slot = font_slot(set);
    fontSources[slot][size].start = data;
    fontSources[slot][size].end = (data != NULL) ? (data + len) : NULL;
    memset(roleFontKeys, 0, sizeof(roleFontKeys));

    return true;
}

#ifdef CONFIG_PIX_FMT_RGB565

/* This specialization is meant for an RGB565 little endian pixel format.
 * Thus, to accomodate for the endianness, the fields in struct rgb565_t have to
 * be written in reversed order.
 *
 * For more details about endianness and bitfield structs see the following web
 * page: http://mjfrazer.org/mjfrazer/bitfields/
 */

typedef struct {
    uint16_t b : 5;
    uint16_t g : 6;
    uint16_t r : 5;
} rgb565_t;

static rgb565_t _true2highColor(color_t true_color)
{
    rgb565_t high_color;
    high_color.r = true_color.r >> 3;
    high_color.g = true_color.g >> 2;
    high_color.b = true_color.b >> 3;

    return high_color;
}

#elif defined CONFIG_PIX_FMT_BW

/**
 * This specialization is meant for black and white pixel format.
 * It is suitable for monochromatic displays with 1 bit per pixel,
 * it will have RGB and grayscale counterparts
 */

typedef enum {
    WHITE = 0,
    BLACK = 1,
} bw_t;

static bw_t _color2bw(color_t true_color)
{
    if (true_color.r == 0 && true_color.g == 0 && true_color.b == 0)
        return WHITE;
    else
        return BLACK;
}

#else
#error Please define a pixel format type into hwconfig.h or meson.build
#endif

#if (CONFIG_GFX_BAND_ROWS > 0) && !defined(CONFIG_PIX_FMT_RGB565)
#error Drawing in bands is supported only on RGB565 displays
#endif

/**
 * The framebuffer, or the band being drawn on targets drawing in bands. It
 * goes in a section of its own, which the linker scripts place where the
 * display DMA can reach it.
 */
#if defined(PLATFORM_LINUX)
static PIXEL_T framebuffer[FB_SIZE];
#else
static PIXEL_T __attribute__((section(".bss.fb"))) framebuffer[FB_SIZE];
#endif

/** Formatted text of gfx_print(). */
static char text[32];

#if CONFIG_GFX_BAND_ROWS > 0
/** First screen row held by the band buffer. */
static int16_t band_y0 = 0;

/* Rows of the clip rectangle as set, before narrowing them to the band. */
static int16_t user_clip_y0 = 0;                        ///< First row
static int16_t user_clip_y1 = CONFIG_SCREEN_HEIGHT - 1; ///< Last row
#else
/** The framebuffer holds the screen from its first row. */
static const int16_t band_y0 = 0;
#endif

/* Clip rectangle in screen space, corners inclusive and narrowed to the band;
 * gfx_setPixel(), which every primitive uses, drops pixels outside it. */
static int16_t clip_x0 = 0;                       ///< First column
static int16_t clip_y0 = 0;                       ///< First row
static int16_t clip_x1 = CONFIG_SCREEN_WIDTH - 1; ///< Last column
static int16_t clip_y1 = GFX_BAND_ROWS - 1;       ///< Last row

/**
 * Set the rows of the clip rectangle, narrowed to the rows of the band being
 * drawn.
 *
 * @param y0: first row.
 * @param y1: last row.
 */
static void set_clip_rows(int16_t y0, int16_t y1)
{
#if CONFIG_GFX_BAND_ROWS > 0
    const int16_t band_y1 = (int16_t)(band_y0 + CONFIG_GFX_BAND_ROWS - 1);

    user_clip_y0 = y0;
    user_clip_y1 = y1;
    if (y0 < band_y0)
        y0 = band_y0;
    if (y1 > band_y1)
        y1 = band_y1;
#endif
    clip_y0 = y0;
    clip_y1 = y1;
}

void gfx_init()
{
    display_init();

    // Clear text buffer
    memset(text, 0x00, 32);
}

void gfx_terminate()
{
    display_terminate();
}

void gfx_beginBand(uint16_t startRow)
{
#if CONFIG_GFX_BAND_ROWS > 0
    band_y0 = startRow;
    set_clip_rows(user_clip_y0, user_clip_y1);
#else
    (void)startRow;
#endif
}

#ifdef CONFIG_SCREEN_RESIZABLE
static uint16_t screen_w = CONFIG_SCREEN_WIDTH;  ///< Width in use
static uint16_t screen_h = CONFIG_SCREEN_HEIGHT; ///< Height in use

void gfx_setScreenSize(uint16_t width, uint16_t height)
{
    screen_w = (width < CONFIG_SCREEN_WIDTH) ? width : CONFIG_SCREEN_WIDTH;
    screen_h = (height < CONFIG_SCREEN_HEIGHT) ? height : CONFIG_SCREEN_HEIGHT;
    gfx_resetClipRect();
}

uint16_t gfx_getScreenWidth(void)
{
    return screen_w;
}

uint16_t gfx_getScreenHeight(void)
{
    return screen_h;
}
#endif

void gfx_renderRows(uint16_t startRow, uint16_t endRow)
{
#if CONFIG_GFX_BAND_ROWS > 0
    int16_t first = (startRow > band_y0) ? startRow : band_y0;
    int16_t end = (int16_t)(band_y0 + CONFIG_GFX_BAND_ROWS);
    if (end > endRow)
        end = endRow;
    if (end > GFX_SCREEN_HEIGHT)
        end = GFX_SCREEN_HEIGHT;
    if (first >= end)
        return;

    display_renderBand((uint16_t)first, (uint16_t)end,
                       &framebuffer[(first - band_y0) * CONFIG_SCREEN_WIDTH]);
#else
    display_renderRows((uint8_t)startRow, (uint8_t)endRow, framebuffer);
#endif
}

void gfx_render()
{
#if CONFIG_GFX_BAND_ROWS > 0
    gfx_renderRows(0, GFX_SCREEN_HEIGHT);
#else
    display_render(framebuffer);
#endif
}

void gfx_clearScreen()
{
    // Set the whole framebuffer to 0x00 = make the screen black
    memset(framebuffer, 0x00, FB_SIZE * sizeof(PIXEL_T));
}

void gfx_fillScreen(color_t color)
{
    point_t origin = { 0, 0 };
    gfx_drawRect(origin, GFX_SCREEN_WIDTH, GFX_SCREEN_HEIGHT, color, true);
}

void gfx_setClipRect(int16_t x, int16_t y, uint16_t width, uint16_t height)
{
    clip_x0 = x;
    clip_x1 = (int16_t)(x + (int16_t)width - 1);
    set_clip_rows(y, (int16_t)(y + (int16_t)height - 1));
}

void gfx_resetClipRect(void)
{
    clip_x0 = 0;
    clip_x1 = GFX_SCREEN_WIDTH - 1;
    set_clip_rows(0, GFX_SCREEN_HEIGHT - 1);
}

inline void gfx_setPixel(point_t pos, color_t color)
{
    if (pos.x >= GFX_SCREEN_WIDTH || pos.y >= GFX_SCREEN_HEIGHT || pos.x < 0
        || pos.y < 0)
        return; // off the screen

    if ((pos.x < clip_x0) || (pos.x > clip_x1) || (pos.y < clip_y0)
        || (pos.y > clip_y1))
        return; // outside the active clip rectangle

    // The clip keeps pos.y inside the rows the buffer holds
    const size_t idx = pos.x + (pos.y - band_y0) * CONFIG_SCREEN_WIDTH;

#ifdef CONFIG_PIX_FMT_RGB565
    // Blend old pixel value and new one
    if (color.alpha < 255) {
        uint8_t alpha = color.alpha;
        rgb565_t new_pixel = _true2highColor(color);
        rgb565_t old_pixel = framebuffer[idx];
        rgb565_t pixel;
        pixel.r = ((255 - alpha) * old_pixel.r + alpha * new_pixel.r) / 255;
        pixel.g = ((255 - alpha) * old_pixel.g + alpha * new_pixel.g) / 255;
        pixel.b = ((255 - alpha) * old_pixel.b + alpha * new_pixel.b) / 255;
        framebuffer[idx] = pixel;
    } else {
        framebuffer[idx] = _true2highColor(color);
    }
#elif defined CONFIG_PIX_FMT_BW
    // Ignore more than half transparent pixels
    if (color.alpha >= 128) {
        const size_t cell = idx / 8;
        const uint8_t elem = idx % 8;
        framebuffer[cell] &= ~(1 << elem);
        framebuffer[cell] |= (_color2bw(color) << elem);
    }
#endif
}

void gfx_drawLine(point_t start, point_t end, color_t color)
{
    int16_t steep = abs(end.y - start.y) > abs(end.x - start.x);

    if (steep) {
        uint16_t tmp;
        // Swap start.x and start.y
        tmp = start.x;
        start.x = start.y;
        start.y = tmp;
        // Swap end.x and end.y
        tmp = end.x;
        end.x = end.y;
        end.y = tmp;
    }

    if (start.x > end.x) {
        uint16_t tmp;
        // Swap start.x and end.x
        tmp = start.x;
        start.x = end.x;
        end.x = tmp;
        // Swap start.y and end.y
        tmp = start.y;
        start.y = end.y;
        end.y = tmp;
    }

    int16_t dx, dy;
    dx = end.x - start.x;
    dy = abs(end.y - start.y);

    int16_t err = dx >> 1;
    int16_t ystep;

    if (start.y < end.y)
        ystep = 1;
    else
        ystep = -1;

    for (; start.x <= end.x; start.x++) {
        point_t pos = { start.y, start.x };
        if (steep)
            gfx_setPixel(pos, color);
        else
            gfx_setPixel(start, color);

        err -= dy;
        if (err < 0) {
            start.y += ystep;
            err += dx;
        }
    }
}

/**
 * Set a run of pixels of one row, as gfx_setPixel() would set each of them but
 * a byte or a pixel at a time: the rectangles behind every widget are drawn
 * with it, and a pixel at a time they cost most of a repaint.
 *
 * @param x0: first column, inside the screen and the clip.
 * @param x1: last column, inside the screen and the clip, not before x0.
 * @param y: row, inside the screen and the clip.
 * @param color: colour.
 */
static void fill_span(int16_t x0, int16_t x1, int16_t y, color_t color)
{
    const size_t row = (size_t)(y - band_y0) * CONFIG_SCREEN_WIDTH;

#ifdef CONFIG_PIX_FMT_RGB565
    if (color.alpha < 255) {
        // Blended: each pixel mixes with what is under it
        for (int16_t x = x0; x <= x1; x++) {
            point_t pos = { x, y };
            gfx_setPixel(pos, color);
        }
        return;
    }

    const rgb565_t px = _true2highColor(color);
    for (size_t i = row + x0; i <= row + x1; i++)
        framebuffer[i] = px;
#elif defined CONFIG_PIX_FMT_BW
    // More than half transparent pixels are not drawn
    if (color.alpha < 128)
        return;

    const uint8_t fill = (_color2bw(color) == BLACK) ? 0xFF : 0x00;
    const size_t first = row + x0;
    const size_t last = row + x1;
    const size_t c0 = first / 8;
    const size_t c1 = last / 8;
    uint8_t m0 = (uint8_t)(0xFF << (first % 8));
    const uint8_t m1 = (uint8_t)(0xFF >> (7 - (last % 8)));

    if (c0 == c1)
        m0 &= m1;
    framebuffer[c0] = (uint8_t)((framebuffer[c0] & ~m0) | (fill & m0));
    if (c0 == c1)
        return;

    if (c1 > c0 + 1)
        memset(&framebuffer[c0 + 1], fill, c1 - c0 - 1);
    framebuffer[c1] = (uint8_t)((framebuffer[c1] & ~m1) | (fill & m1));
#endif
}

void gfx_drawRect(point_t start, uint16_t width, uint16_t height, color_t color,
                  bool fill)
{
    if (width == 0)
        return;
    if (height == 0)
        return;
    uint16_t x_max = start.x + width - 1;
    uint16_t y_max = start.y + height - 1;
    if (x_max > (GFX_SCREEN_WIDTH - 1))
        x_max = GFX_SCREEN_WIDTH - 1;
    if (y_max > (GFX_SCREEN_HEIGHT - 1))
        y_max = GFX_SCREEN_HEIGHT - 1;

    // Visit only the pixels inside the clip and the screen, which in a band
    // is a few rows
    int16_t x_from = (start.x > clip_x0) ? start.x : clip_x0;
    int16_t y_from = (start.y > clip_y0) ? start.y : clip_y0;
    int16_t x_to = ((int16_t)x_max < clip_x1) ? (int16_t)x_max : clip_x1;
    int16_t y_to = ((int16_t)y_max < clip_y1) ? (int16_t)y_max : clip_y1;
    if (x_from < 0)
        x_from = 0;
    if (y_from < 0)
        y_from = 0;
    if (x_to > GFX_SCREEN_WIDTH - 1)
        x_to = GFX_SCREEN_WIDTH - 1;
    if (y_to > GFX_SCREEN_HEIGHT - 1)
        y_to = GFX_SCREEN_HEIGHT - 1;
    if ((x_from > x_to) || (y_from > y_to))
        return;

    for (int16_t y = y_from; y <= y_to; y++) {
        // Without fill, the first and last rows whole, the others at the
        // first and last columns only
        if (fill || (y == start.y) || (y == (int16_t)y_max)) {
            fill_span(x_from, x_to, y, color);
            continue;
        }

        if ((start.x >= x_from) && (start.x <= x_to))
            fill_span(start.x, start.x, y, color);
        if (((int16_t)x_max != start.x) && ((int16_t)x_max >= x_from)
            && ((int16_t)x_max <= x_to))
            fill_span((int16_t)x_max, (int16_t)x_max, y, color);
    }
}

void gfx_drawCircle(point_t start, uint16_t r, color_t color)
{
    int16_t f = 1 - r;
    int16_t ddF_x = 1;
    int16_t ddF_y = -2 * r;
    int16_t x = 0;
    int16_t y = r;

    point_t pos = start;
    pos.y += r;
    gfx_setPixel(pos, color);
    pos.y -= 2 * r;
    gfx_setPixel(pos, color);
    pos.y += r;
    pos.x += r;
    gfx_setPixel(pos, color);
    pos.x -= 2 * r;
    gfx_setPixel(pos, color);

    while (x < y) {
        if (f >= 0) {
            y--;
            ddF_y += 2;
            f += ddF_y;
        }

        x++;
        ddF_x += 2;
        f += ddF_x;

        pos.x = start.x + x;
        pos.y = start.y + y;
        gfx_setPixel(pos, color);
        pos.x = start.x - x;
        pos.y = start.y + y;
        gfx_setPixel(pos, color);
        pos.x = start.x + x;
        pos.y = start.y - y;
        gfx_setPixel(pos, color);
        pos.x = start.x - x;
        pos.y = start.y - y;
        gfx_setPixel(pos, color);
        pos.x = start.x + y;
        pos.y = start.y + x;
        gfx_setPixel(pos, color);
        pos.x = start.x - y;
        pos.y = start.y + x;
        gfx_setPixel(pos, color);
        pos.x = start.x + y;
        pos.y = start.y - x;
        gfx_setPixel(pos, color);
        pos.x = start.x - y;
        pos.y = start.y - x;
        gfx_setPixel(pos, color);
    }
}

/**
 * Decode one UTF-8 code point, never reading past a NUL; a malformed sequence
 * decodes as its first byte.
 *
 * @param s: text.
 * @param cp: decoded code point.
 * @return bytes consumed, at least 1.
 */
static uint8_t utf8_decode(const char *s, uint32_t *cp)
{
    uint8_t b0 = (uint8_t)s[0];
    if (b0 < 0x80u) {
        *cp = b0;
        return 1;
    }
    if (((b0 & 0xE0u) == 0xC0u) && ((s[1] & 0xC0) == 0x80)) {
        *cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint8_t)(s[1] & 0x3F);
        return 2;
    }
    if (((b0 & 0xF0u) == 0xE0u) && ((s[1] & 0xC0) == 0x80)
        && ((s[2] & 0xC0) == 0x80)) {
        *cp = ((uint32_t)(b0 & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3F) << 6)
            | (uint8_t)(s[2] & 0x3F);
        return 3;
    }
    if (((b0 & 0xF8u) == 0xF0u) && ((s[1] & 0xC0) == 0x80)
        && ((s[2] & 0xC0) == 0x80) && ((s[3] & 0xC0) == 0x80)) {
        *cp = ((uint32_t)(b0 & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3F) << 12)
            | ((uint32_t)(s[2] & 0x3F) << 6) | (uint8_t)(s[3] & 0x3F);
        return 4;
    }
    *cp = b0;
    return 1;
}

/**
 * Compute the pixel size of the first text line
 * @param f: font used as the source of glyphs
 * @param text: the input text
 * @param length: the length of the input text, used for boundary checking
 * @param max_width: right-edge pixel limit for line measurement
 * @return the line width in pixels
 */
static inline uint16_t get_line_size(const struct lvFont *f, const char *text,
                                     uint16_t length, uint16_t max_width)
{
    uint16_t line_size = 0;
    struct lvGlyph glyph;
    uint16_t i = 0;
    while ((i < length) && (text[i] != '\n') && (text[i] != '\r')) {
        uint32_t cp;
        i += utf8_decode(&text[i], &cp);
        if (!lvFont_getGlyph(f, cp, &glyph))
            continue;
        if (line_size + glyph.adv_w <= max_width)
            line_size += glyph.adv_w;
        else
            break;
    }

    return line_size;
}

/**
 * Compute the start x coordinate of a new line of given pixel size
 * @param alignment: enum representing the text alignment
 * @param line_size: the size of the current text line in pixels
 * @param startx: left-edge x position of the text block
 * @param max_width: right-edge pixel limit (width of the text region)
 */
static inline uint16_t get_reset_x(textAlign_t alignment, uint16_t line_size,
                                   uint16_t startx, uint16_t max_width)
{
    switch (alignment) {
        case TEXT_ALIGN_LEFT:
            return startx;
        case TEXT_ALIGN_CENTER:
            return (max_width - line_size) / 2;
        case TEXT_ALIGN_RIGHT:
            return max_width - line_size - startx;
    }

    return 0;
}

uint8_t gfx_getFontHeight(fontSize_t size)
{
    /* The cap height, proxied by the '|' glyph box. */
    const struct lvFont *f = get_font(size);
    struct lvGlyph glyph;
    if (lvFont_getGlyph(f, '|', &glyph))
        return (uint8_t)glyph.box_h;
    return (uint8_t)f->ascent;
}

uint8_t gfx_getFontAscent(fontSize_t size)
{
    return (uint8_t)get_font(size)->ascent;
}

uint8_t gfx_getFontLineHeight(fontSize_t size)
{
    return (uint8_t)get_font(size)->line_height;
}

uint16_t gfx_getTextWidth(fontSize_t size, const char *buf)
{
    return get_line_size(get_font(size), buf, strlen(buf), GFX_SCREEN_WIDTH);
}

point_t gfx_printBuffer(point_t start, fontSize_t size, textAlign_t alignment,
                        color_t color, const char *buf)
{
    return gfx_printBufferClipped(start, size, alignment, color, buf,
                                  GFX_SCREEN_WIDTH, 0, GFX_SCREEN_HEIGHT - 1);
}

uint16_t gfx_measureText(fontSize_t size, const char *buf, uint16_t start_x,
                         uint16_t max_x, size_t char_count)
{
    const struct lvFont *f = get_font(size);
    size_t len = strlen(buf);
    if (char_count < len)
        len = char_count;

    uint16_t cur_x = start_x;
    uint16_t cur_y = f->line_height;
    struct lvGlyph glyph;

    unsigned i = 0;
    while (i < len) {
        char c = buf[i];

        if (c == '\n') {
            cur_x = start_x;
            cur_y += f->line_height;
            i++;
            continue;
        } else if (c == '\r') {
            cur_x = start_x;
            i++;
            continue;
        }

        uint32_t cp;
        i += utf8_decode(&buf[i], &cp);
        if (!lvFont_getGlyph(f, cp, &glyph))
            continue;

        if (cur_x + glyph.adv_w > max_x) {
            cur_x = start_x;
            cur_y += f->line_height;
        }

        cur_x += glyph.adv_w;
    }

    return cur_y;
}

int16_t gfx_scrollOffsetForCursor(fontSize_t size, const char *buf,
                                  size_t cursor_pos, uint16_t start_x,
                                  uint16_t max_x, int16_t visible_h)
{
    /* Measuring cursor_pos + 1 characters yields the y extent of the line the
     * cursor sits on, so guard the increment against wrapping. */
    size_t count = (cursor_pos == SIZE_MAX) ? SIZE_MAX : cursor_pos + 1;
    uint16_t cursor_y = gfx_measureText(size, buf, start_x, max_x, count);

    if ((int16_t)cursor_y > visible_h)
        return (int16_t)cursor_y - visible_h;

    return 0;
}

#ifdef CONFIG_PIX_FMT_BW
/**
 * Draw one row of a glyph on a 1bpp display: its set pixels as runs, clipped
 * once per row and filled a byte at a time, which draws what setting each
 * pixel inside the limits of gfx_printBufferClipped() does.
 *
 * @param g: glyph.
 * @param yy: row of the glyph.
 * @param x0: screen column of the glyph's first column.
 * @param row: screen row, inside the clip rectangle's rows.
 * @param max_x: first column past the text.
 * @param clip_top_y: first row the text may draw.
 * @param clip_bot_y: last row the text may draw.
 * @param color: colour.
 */
static void draw_glyph_row(const struct lvGlyph *g, uint16_t yy, int16_t x0,
                           int16_t row, uint16_t max_x, int16_t clip_top_y,
                           int16_t clip_bot_y, color_t color)
{
    if ((row < clip_top_y) || (row > clip_bot_y) || (row < 0)
        || (row >= GFX_SCREEN_HEIGHT))
        return;

    int16_t lo = (clip_x0 > 0) ? clip_x0 : 0;
    int16_t hi = clip_x1;
    if (hi > (int16_t)max_x - 1)
        hi = (int16_t)max_x - 1;
    if (hi > GFX_SCREEN_WIDTH - 1)
        hi = GFX_SCREEN_WIDTH - 1;

    const bool oneBit = (g->src->bpp == 1);
    const uint32_t first = g->bmp_bit + (uint32_t)yy * g->box_w;
    int16_t runFrom = -1;
    for (uint16_t xx = 0; xx <= g->box_w; xx++) {
        bool on = false;
        if (xx < g->box_w) {
            const uint32_t p = first + xx;
            on = oneBit ? (((g->bmp[p >> 3] >> (7 - (p & 7))) & 1u) != 0) :
                          (lvGlyph_pixelRaw(g, xx, yy) >= 128);
        }

        if (on && (runFrom < 0)) {
            runFrom = (int16_t)xx;
        } else if (!on && (runFrom >= 0)) {
            int16_t a = (int16_t)(x0 + runFrom);
            int16_t b = (int16_t)(x0 + (int16_t)xx - 1);
            if (a < lo)
                a = lo;
            if (b > hi)
                b = hi;
            if (a <= b)
                fill_span(a, b, row, color);
            runFrom = -1;
        }
    }
}
#endif

point_t gfx_printBufferClipped(point_t start, fontSize_t size,
                               textAlign_t alignment, color_t color,
                               const char *buf, uint16_t max_x,
                               int16_t clip_top_y, int16_t clip_bot_y)
{
    const struct lvFont *f = get_font(size);

    size_t len = strlen(buf);

    uint16_t line_size = get_line_size(f, buf, (uint16_t)len, max_x);
    uint16_t max_line_size = line_size;
    uint16_t origin_x = start.x;
    uint16_t reset_x = get_reset_x(alignment, line_size, origin_x, max_x);
    start.x = reset_x;
    int16_t saved_start_y = start.y;
    uint16_t line_h = 0;
    struct lvGlyph glyph;

    unsigned i = 0;
    while (i < len) {
        /* Even the topmost pixel of the next glyph falls below clip_bot_y. */
        if ((int16_t)(start.y - (int16_t)f->line_height) > clip_bot_y)
            break;

        char c = buf[i];

        /* Handle control characters before looking up the glyph. */
        if (c == '\n') {
            if (line_size > max_line_size)
                max_line_size = line_size;
            line_size = get_line_size(f, &buf[i + 1], (uint16_t)(len - (i + 1)),
                                      max_x);
            if (alignment == TEXT_ALIGN_CENTER
                || alignment == TEXT_ALIGN_RIGHT) {
                start.x = reset_x = get_reset_x(alignment, line_size, origin_x,
                                                max_x);
            } else {
                start.x = reset_x;
            }
            start.y += f->line_height;
            i++;
            continue;
        } else if (c == '\r') {
            start.x = reset_x;
            i++;
            continue;
        }

        uint32_t cp;
        uint8_t clen = utf8_decode(&buf[i], &cp);
        if (!lvFont_getGlyph(f, cp, &glyph)) {
            i += clen;
            continue;
        }

        uint16_t w = glyph.box_w, h = glyph.box_h;
        int16_t xo = glyph.ofs_x;
        /* Lines are anchored at the baseline, while ofs_y is the baseline to
         * the bottom of the glyph box. */
        int16_t top = -(int16_t)(glyph.ofs_y + (int16_t)h);
        line_h = h;

        /* Wrap when the glyph would exceed the right-edge limit. */
        if (start.x + glyph.adv_w > max_x) {
            if (line_size > max_line_size)
                max_line_size = line_size;
            line_size = get_line_size(f, &buf[i], (uint16_t)(len - i), max_x);
            start.x = reset_x = get_reset_x(alignment, line_size, origin_x,
                                            max_x);
            start.y += f->line_height;
        }

        /* A glyph wholly outside the clip rectangle, as most are when
         * drawing a band, draws nothing: skip decoding it. */
        const int16_t glyph_x0 = (int16_t)(start.x + xo);
        const int16_t glyph_y0 = (int16_t)(start.y + top);
        if ((glyph_y0 > clip_y1) || ((glyph_y0 + (int16_t)h) <= clip_y0)
            || (glyph_x0 > clip_x1) || ((glyph_x0 + (int16_t)w) <= clip_x0)) {
            start.x += glyph.adv_w;
            i += clen;
            continue;
        }

        /* Colour displays blend each row's decoded coverage; a glyph too wide
         * to decode is read pixel by pixel (uncompressed fonts only). 1bpp
         * displays threshold the coverage. */
#ifdef CONFIG_PIX_FMT_RGB565
        struct lvGlyphRows rows;
        uint8_t cov[LV_GLYPH_MAX_WIDTH];
        const bool decoded = lvGlyph_beginRows(&glyph, &rows);
#endif
        for (uint16_t yy = 0; yy < h; yy++) {
            /* Rows are decoded in order: decode those above the clip without
             * drawing them, and stop below it. */
            const int16_t row = (int16_t)(glyph_y0 + yy);
            if (row > clip_y1)
                break;
#ifdef CONFIG_PIX_FMT_RGB565
            if (decoded)
                lvGlyph_nextRow(&rows, cov);
#endif
            if (row < clip_y0)
                continue;
#ifdef CONFIG_PIX_FMT_RGB565
            for (uint16_t xx = 0; xx < w; xx++) {
                uint8_t a = decoded ? cov[xx] :
                                      lvGlyph_pixelRaw(&glyph, xx, yy);
                if (a == 0)
                    continue;
                int16_t px = (int16_t)(start.x + xo + xx);
                int16_t py = (int16_t)(start.y + top + yy);

                if (py >= clip_top_y && py <= clip_bot_y && py >= 0 && px >= 0
                    && px < (int16_t)max_x) {
                    point_t pos = { (uint16_t)px, (uint16_t)py };
                    /* Modulate the text colour's alpha by the glyph coverage;
                     * gfx_setPixel blends over the framebuffer. */
                    color_t c = color;
                    c.alpha =
                        (uint8_t)(((uint16_t)color.alpha * a + 127) / 255);
                    gfx_setPixel(pos, c);
                }
            }
#else
            draw_glyph_row(&glyph, yy, glyph_x0, row, max_x, clip_top_y,
                           clip_bot_y, color);
#endif
        }

        start.x += glyph.adv_w;
        i += clen;
    }

    if (line_size > max_line_size)
        max_line_size = line_size;
    point_t text_size = { 0, 0 };
    text_size.x = max_line_size;
    text_size.y = (start.y - saved_start_y) + line_h;
    return text_size;
}

point_t gfx_print(point_t start, fontSize_t size, textAlign_t alignment,
                  color_t color, const char *fmt, ...)
{
    // Get format string and arguments from var char
    va_list ap;
    va_start(ap, fmt);
    vsniprintf(text, sizeof(text) - 1, fmt, ap);
    va_end(ap);

    return gfx_printBuffer(start, size, alignment, color, text);
}
