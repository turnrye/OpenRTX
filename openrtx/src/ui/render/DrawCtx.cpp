/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "render/DrawCtx.hpp"
#include "style/Theme.hpp"
#include "style/Symbols.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ortxui
{

/** Most squared distances a circle's edge table holds: radii to 16 whole */
static constexpr int EDGE_MAX = 64;

/**
 * Alpha of a circle's edge pixels by squared distance from the centre, worked
 * out once for each distance the edge has rather than for each pixel.
 */
struct CircleEdge {
    int first;                           ///< Squared distance of alpha[0]
    int last;                            ///< Last squared distance of the edge
    std::array<uint8_t, EDGE_MAX> alpha; ///< Alpha of each, 0 not drawn

    /**
     * Work the alphas out.
     *
     * @param lo: first squared distance of the edge.
     * @param hi: last squared distance of the edge.
     * @param a: the colour's alpha.
     * @param coverage: coverage of a pixel at a distance from the centre.
     */
    template <typename Coverage>
    void fill(int lo, int hi, uint8_t a, Coverage coverage)
    {
        first = lo;
        last = std::min(hi, lo + EDGE_MAX - 1);
        for (int d2 = first; d2 <= last; d2++) {
            const float cov = coverage(std::sqrt(static_cast<float>(d2)));
            alpha[d2 - first] =
                (cov <= 0.0f) ? 0 :
                                static_cast<uint8_t>(a * std::min(cov, 1.0f));
        }
    }
};

/** An edge table worked out, and what it is for. */
struct KeptEdge {
    CircleEdge edge; ///< The table
    uint16_t r;      ///< Its radius
    uint8_t alpha;   ///< Its colour's alpha
    bool ring;       ///< A ring's, else a disc's
    bool valid;      ///< Worked out
};

/** Edge tables kept: a screen draws circles of a few radii, over and over */
static std::array<KeptEdge, 4> keptEdges;
static size_t oldestEdge; ///< Entry of keptEdges to replace next

DrawCtx::DrawCtx(const Rect &bounds) : clipRect(bounds)
{
    gfx_setClipRect(bounds.x, bounds.y, bounds.w, bounds.h);
}

/**
 * Narrow a span of offsets from an origin to those landing inside the clip,
 * so that loops over a shape's bounding box skip what would be clipped.
 *
 * @param lo: first offset, raised to the first one inside.
 * @param hi: last offset, lowered to the last one inside.
 * @param origin: coordinate the offsets are from.
 * @param first: first coordinate inside the clip.
 * @param last: last coordinate inside the clip.
 */
static void clipSpan(int &lo, int &hi, int origin, int first, int last)
{
    if (origin + lo < first)
        lo = first - origin;
    if (origin + hi > last)
        hi = last - origin;
}

void DrawCtx::pushClip(const Rect &r)
{
    clipStack[clipDepth++] = clipRect;
    clipRect = intersect(clipRect, r);
    gfx_setClipRect(clipRect.x, clipRect.y, clipRect.w, clipRect.h);
}

void DrawCtx::popClip()
{
    clipRect = clipStack[--clipDepth];
    gfx_setClipRect(clipRect.x, clipRect.y, clipRect.w, clipRect.h);
}

void DrawCtx::clearScreen(Sem bg)
{
    gfx_fillScreen(themeColor(bg));
}

void DrawCtx::fillRect(const Rect &r, Sem color)
{
    if (r.empty())
        return;

    const point_t start = { r.x, r.y };
    gfx_drawRect(start, r.w, r.h, themeColor(color), true);
}

void DrawCtx::fillRoundRect(const Rect &box, uint16_t radius, Sem color)
{
    if (box.empty())
        return;

    uint16_t rr = radius;
    if (rr > box.w / 2)
        rr = box.w / 2;
    if (rr > box.h / 2)
        rr = box.h / 2;
    if (rr == 0) {
        fillRect(box, color);
        return;
    }

    const int16_t x0 = box.x;
    const int16_t y0 = box.y;
    const int16_t x1 = static_cast<int16_t>(box.x + box.w - 1);
    const int16_t y1 = static_cast<int16_t>(box.y + box.h - 1);

    /* Middle band (full height) plus the two side bands between the corners. */
    fillRect({ static_cast<int16_t>(x0 + rr), y0,
               static_cast<uint16_t>(box.w - 2 * rr), box.h },
             color);
    fillRect({ x0, static_cast<int16_t>(y0 + rr), rr,
               static_cast<uint16_t>(box.h - 2 * rr) },
             color);
    fillRect({ static_cast<int16_t>(x1 - rr + 1), static_cast<int16_t>(y0 + rr),
               rr, static_cast<uint16_t>(box.h - 2 * rr) },
             color);

    /* Anti-aliased corners: a fillCircle at each corner centre rounds it.
     * In an opaque colour, the rest of each circle lands on the bands, in
     * the same colour, unless the box is narrow enough for a circle to reach
     * another corner: then only its corner square needs drawing. */
    const int16_t cl = static_cast<int16_t>(x0 + rr);
    const int16_t cr = static_cast<int16_t>(x1 - rr);
    const int16_t ct = static_cast<int16_t>(y0 + rr);
    const int16_t cb = static_cast<int16_t>(y1 - rr);
    const bool corners = (themeColor(color).alpha == 255) && (box.w > 3 * rr)
                      && (box.h > 3 * rr);
    const auto corner = [&](Point c, int16_t x, int16_t y) {
        if (corners)
            pushClip({ x, y, rr, rr });
        fillCircle(c, rr, color);
        if (corners)
            popClip();
    };
    corner({ cl, ct }, x0, y0);
    corner({ cr, ct }, static_cast<int16_t>(cr + 1), y0);
    corner({ cl, cb }, x0, static_cast<int16_t>(cb + 1));
    corner({ cr, cb }, static_cast<int16_t>(cr + 1),
           static_cast<int16_t>(cb + 1));
}

void DrawCtx::drawRect(const Rect &r, Sem color)
{
    if (r.empty())
        return;

    const point_t start = { r.x, r.y };
    gfx_drawRect(start, r.w, r.h, themeColor(color), false);
}

/**
 * Get the largest integer whose square is at most n.
 *
 * @param n: the bound.
 * @return the root, -1 if n is negative.
 */
static int floorSqrt(int n)
{
    if (n < 0)
        return -1;

    int root = 0;
    for (int bit = 1 << 14; bit != 0; bit >>= 2) {
        if (n >= root + bit) {
            n -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }

    return root;
}

/**
 * Get the edge table of a circle, from those kept or worked out and kept in
 * place of the oldest.
 *
 * @param r: radius.
 * @param a: the colour's alpha.
 * @param ring: a ring, else a disc.
 * @param lo: first squared distance of the edge.
 * @param hi: last squared distance of the edge.
 * @param coverage: coverage of a pixel at a distance from the centre.
 * @return the table.
 */
template <typename Coverage>
static const CircleEdge &edgeTable(uint16_t r, uint8_t a, bool ring, int lo,
                                   int hi, Coverage coverage)
{
    for (const KeptEdge &k : keptEdges) {
        if (k.valid && (k.r == r) && (k.alpha == a) && (k.ring == ring))
            return k.edge;
    }

    KeptEdge &k = keptEdges[oldestEdge];
    oldestEdge = (oldestEdge + 1) % keptEdges.size();
    k.edge.fill(lo, hi, a, coverage);
    k.r = r;
    k.alpha = a;
    k.ring = ring;
    k.valid = true;
    return k.edge;
}

/**
 * Draw the pixels of a circle's row whose offsets from the centre lie in
 * [lo, hi] and inside the clip, each with its coverage: from the table when
 * it holds the distance, else worked out.
 *
 * @param c: centre.
 * @param dy: offset of the row.
 * @param lo: first offset.
 * @param hi: last offset.
 * @param dx0: first offset inside the clip.
 * @param dx1: last offset inside the clip.
 * @param col: colour.
 * @param edge: alphas by squared distance.
 * @param coverage: coverage of a pixel at a distance from the centre.
 */
template <typename Coverage>
static void circleEdge(Point c, int dy, int lo, int hi, int dx0, int dx1,
                       const color_t &col, const CircleEdge &edge,
                       Coverage coverage)
{
    lo = std::max(lo, dx0);
    hi = std::min(hi, dx1);
    for (int dx = lo; dx <= hi; dx++) {
        const int d2 = dx * dx + dy * dy;
        color_t p = col;
        if ((d2 >= edge.first) && (d2 <= edge.last)) {
            p.alpha = edge.alpha[d2 - edge.first];
            if (p.alpha == 0)
                continue;
        } else {
            const float cov = coverage(std::sqrt(static_cast<float>(d2)));
            if (cov <= 0.0f)
                continue;
            p.alpha = static_cast<uint8_t>(col.alpha * std::min(cov, 1.0f));
        }
        gfx_setPixel({ static_cast<int16_t>(c.x + dx),
                       static_cast<int16_t>(c.y + dy) },
                     p);
    }
}

void DrawCtx::drawCircle(Point c, uint16_t r, Sem color)
{
    /* Anti-aliased ~1px ring: coverage peaks on the radius and fades either
     * side; gfx_setPixel blends the modulated alpha (thresholded on mono).
     * Only pixels less than 1px from the radius have any, so each row skips
     * the inside, within r - 1 of the centre. */
    const color_t col = themeColor(color);
    const float rf = static_cast<float>(r);
    const auto coverage = [rf](float dist) {
        return 1.0f - std::fabs(dist - rf);
    };
    const int ri = static_cast<int>(r);
    const int R = ri + 1;
    const CircleEdge &edge =
        edgeTable(r, col.alpha, true, (ri >= 1) ? ((ri - 1) * (ri - 1) + 1) : 0,
                  R * R - 1, coverage);

    int dy0 = -R, dy1 = R, dx0 = -R, dx1 = R;
    clipSpan(dy0, dy1, c.y, clipRect.y, clipRect.bottom());
    clipSpan(dx0, dx1, c.x, clipRect.x, clipRect.right());
    for (int dy = dy0; dy <= dy1; dy++) {
        const int outer = floorSqrt(R * R - 1 - dy * dy);
        if (outer < 0)
            continue;
        const int inner = (ri >= 1) ? floorSqrt((ri - 1) * (ri - 1) - dy * dy) :
                                      -1;
        circleEdge(c, dy, -outer, -inner - 1, dx0, dx1, col, edge, coverage);
        circleEdge(c, dy, std::max(inner + 1, -inner), outer, dx0, dx1, col,
                   edge, coverage);
    }
}

void DrawCtx::fillCircle(Point c, uint16_t r, Sem color)
{
    /* Anti-aliased disc: full coverage inside with a 1px soft edge. A pixel
     * within r - 0.5 of the centre is covered (d^2 <= r^2 - r, from r = 1)
     * and one past r + 0.5 is not (d^2 > r^2 + r): each row fills the first
     * as one span and works out the coverage of the edge between them only. */
    const color_t col = themeColor(color);
    const float rf = static_cast<float>(r);
    const auto coverage = [rf](float dist) { return rf + 0.5f - dist; };
    const int ri = static_cast<int>(r);
    const int R = ri + 1;
    const CircleEdge &edge = edgeTable(r, col.alpha, false,
                                       (ri >= 1) ? (ri * ri - ri + 1) : 0,
                                       ri * ri + ri, coverage);

    int dy0 = -R, dy1 = R, dx0 = -R, dx1 = R;
    clipSpan(dy0, dy1, c.y, clipRect.y, clipRect.bottom());
    clipSpan(dx0, dx1, c.x, clipRect.x, clipRect.right());
    for (int dy = dy0; dy <= dy1; dy++) {
        const int outer = floorSqrt(ri * ri + ri - dy * dy);
        if (outer < 0)
            continue;
        const int inner = (ri >= 1) ? floorSqrt(ri * ri - ri - dy * dy) : -1;
        circleEdge(c, dy, -outer, -inner - 1, dx0, dx1, col, edge, coverage);
        circleEdge(c, dy, std::max(inner + 1, -inner), outer, dx0, dx1, col,
                   edge, coverage);

        const int lo = std::max(-inner, dx0);
        const int hi = std::min(inner, dx1);
        if (lo <= hi)
            gfx_drawRect({ static_cast<int16_t>(c.x + lo),
                           static_cast<int16_t>(c.y + dy) },
                         static_cast<uint16_t>(hi - lo + 1), 1, col, true);
    }
}

void DrawCtx::line(Point a, Point b, Sem color)
{
    const point_t start = { a.x, a.y };
    const point_t end = { b.x, b.y };
    gfx_drawLine(start, end, themeColor(color));
}

void DrawCtx::lineAA(Point a, Point b, Sem color, float width)
{
    const color_t col = themeColor(color);
    const float x0 = a.x, y0 = a.y, x1 = b.x, y1 = b.y;
    const float dx = x1 - x0, dy = y1 - y0;
    const float len2 = dx * dx + dy * dy;
    const float half = width * 0.5f;

    /* Rasterise the segment's bounding box (padded), shading each pixel by its
     * coverage = how far its centre is inside the stroke's half-width. */
    const int minx =
        static_cast<int>(std::floor(std::fmin(x0, x1) - half - 1.0f));
    const int maxx =
        static_cast<int>(std::ceil(std::fmax(x0, x1) + half + 1.0f));
    const int miny =
        static_cast<int>(std::floor(std::fmin(y0, y1) - half - 1.0f));
    const int maxy =
        static_cast<int>(std::ceil(std::fmax(y0, y1) + half + 1.0f));

    int px0 = minx, px1 = maxx, py0 = miny, py1 = maxy;
    clipSpan(px0, px1, 0, clipRect.x, clipRect.right());
    clipSpan(py0, py1, 0, clipRect.y, clipRect.bottom());

    for (int py = py0; py <= py1; py++) {
        for (int px = px0; px <= px1; px++) {
            /* Distance from the pixel centre to the segment. */
            const float fx = px - x0, fy = py - y0;
            const float proj = (len2 > 0.0f) ? ((fx * dx + fy * dy) / len2) :
                                               0.0f;
            const float t = std::min(std::max(proj, 0.0f), 1.0f);
            const float cx = x0 + t * dx, cy = y0 + t * dy;
            const float dist =
                std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
            const float cov = half + 0.5f - dist;
            if (cov <= 0.0f)
                continue;
            color_t p = col;
            p.alpha = static_cast<uint8_t>(col.alpha * std::min(cov, 1.0f));
            gfx_setPixel({ static_cast<int16_t>(px), static_cast<int16_t>(py) },
                         p);
        }
    }
}

point_t DrawCtx::text(Point at, fontSize_t size, textAlign_t align, Sem color,
                      const char *str)
{
    const point_t start = { at.x, at.y };
    return gfx_printBuffer(start, size, align, themeColor(color), str);
}

void DrawCtx::textInBox(const Rect &box, fontSize_t size, textAlign_t align,
                        Sem color, const char *str)
{
    const int tw = static_cast<int>(gfx_getTextWidth(size, str));
    const int ascent = static_cast<int>(gfx_getFontAscent(size));
    const int lineH = static_cast<int>(gfx_getFontLineHeight(size));

    int16_t x = box.x;
    if (align == TEXT_ALIGN_CENTER)
        x = static_cast<int16_t>(box.x + (static_cast<int>(box.w) - tw) / 2);
    else if (align == TEXT_ALIGN_RIGHT)
        x = static_cast<int16_t>(box.x + static_cast<int>(box.w) - tw);

    /* Centre the line box (ascent + descent) in the box, so tall glyphs and
     * descenders fit. */
    const int16_t baseline = static_cast<int16_t>(
        box.y + (static_cast<int>(box.h) - lineH) / 2 + ascent);
    const point_t start = { x, baseline };
    gfx_printBuffer(start, size, TEXT_ALIGN_LEFT, themeColor(color), str);
}

/**
 * Move a cut back to the start of the UTF-8 sequence it falls in, so the
 * text before it never ends in part of a character.
 *
 * @param s: text.
 * @param n: cut, in bytes from the start of the text.
 * @return the cut, at a character boundary.
 */
static size_t utf8Boundary(const char *s, size_t n)
{
    while ((n > 0) && ((static_cast<uint8_t>(s[n]) & 0xC0u) == 0x80u))
        n--;

    return n;
}

void DrawCtx::textInBoxEllipsized(const Rect &box, fontSize_t size,
                                  textAlign_t align, Sem color, const char *str)
{
    if (gfx_getTextWidth(size, str) <= box.w) {
        textInBox(box, size, align, color, str);
        return;
    }

    /* Too wide: drop trailing characters until the prefix plus the ellipsis
     * glyph (U+2026, from the fallback font) fits. */
    static constexpr char ELLIPSIS[] = SYMBOL_ELLIPSIS;
    const uint16_t ellW = gfx_getTextWidth(size, ELLIPSIS);

    char buf[64];
    size_t n = utf8Boundary(str, strnlen(str, sizeof(buf) - sizeof(ELLIPSIS)));
    memcpy(buf, str, n);
    buf[n] = '\0';
    while ((n > 0)
           && (static_cast<uint16_t>(gfx_getTextWidth(size, buf) + ellW)
               > box.w)) {
        n = utf8Boundary(buf, n - 1);
        buf[n] = '\0';
    }
    memcpy(buf + n, ELLIPSIS, sizeof(ELLIPSIS)); /* includes the NUL */
    textInBox(box, size, align, color, buf);
}

void DrawCtx::textWrapped(Point at, fontSize_t size, Sem color, const char *str,
                          int16_t maxX, int16_t clipTop, int16_t clipBot)
{
    const point_t start = { at.x, at.y };
    gfx_printBufferClipped(start, size, TEXT_ALIGN_LEFT, themeColor(color), str,
                           static_cast<uint16_t>(maxX), clipTop, clipBot);
}

} // namespace ortxui
