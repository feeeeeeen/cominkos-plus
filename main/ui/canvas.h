/**
 * @file canvas.h
 * @brief Drawing in portrait coordinates (684 x 1216) on a native
 *        landscape 4 bpp frame (EPDiy layout).
 *
 * Levels are 0 (black) .. 15 (white). Text uses the built-in UI font and
 * blends its 2-bit coverage over what is already drawn. Text functions take
 * the font size: Large (default) for the fixed UI text, Small for text from
 * the SD card (titles, folder names) and notes; and the weight: Regular
 * (default) or Bold (large only). Glyphs are placed on a line of
 * LineHeight(size) pixels starting at y; a few rare ones (accented capitals)
 * reach a little above or below it.
 *
 * Shapes (rounded rectangles, circles, polygons) have smooth edges: each
 * edge pixel is blended toward the level by how much of it the shape covers
 * (4 x 4 samples per pixel, 16 steps). Inside pixels are set to the level.
 */

#pragma once

#include <cstdint>
#include <string>

#include "ui_font.h"

namespace ui {

enum class Align : uint8_t { Left, Center, Right };

struct Rect {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    bool Contains(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

/** @brief A polygon corner, in pixel-edge coordinates (pixel (x, y) spans x .. x + 1). */
struct Point {
    int x = 0;
    int y = 0;
};

class Canvas {
public:
    /** @brief Wrap a frame of native_w x native_h pixels (portrait is native_h wide). */
    Canvas(uint8_t* frame, int native_w, int native_h);

    int Width() const { return native_h_; }
    int Height() const { return native_w_; }

    void Fill(uint8_t level);
    void FillRect(const Rect& r, uint8_t level);
    /** @brief Outline drawn inside `r`. */
    void StrokeRect(const Rect& r, int thickness, uint8_t level);
    void SetPixel(int x, int y, uint8_t level);
    uint8_t GetPixel(int x, int y) const;

    /**
     * @brief Fill `r` with its corners rounded to `radius` (clamped to half
     *        the shorter side; 0 is FillRect).
     */
    void FillRoundRect(const Rect& r, int radius, uint8_t level);

    /**
     * @brief Outline of a rounded rectangle, drawn inside `r`; the inner edge
     *        is rounded to radius - thickness. What is inside is left as it is.
     */
    void StrokeRoundRect(const Rect& r, int radius, int thickness, uint8_t level);

    /** @brief Fill the circle in the square {x, y, d, d} (d = diameter). */
    void FillCircle(int x, int y, int d, uint8_t level);

    /** @brief Ring of `thickness` inside the square {x, y, d, d}. */
    void StrokeCircle(int x, int y, int d, int thickness, uint8_t level);

    /**
     * @brief Fill a polygon (even-odd rule; any shape, slanted edges smooth).
     * @param points corners in order, `count` >= 3
     */
    void FillPolygon(const Point* points, int count, uint8_t level);

    /** @brief Fill the triangle a-b-c. */
    void FillTriangle(Point a, Point b, Point c, uint8_t level) {
        const Point points[3] = {a, b, c};
        FillPolygon(points, 3, level);
    }

    /**
     * @brief Draw a 1-bit mask (main/ui/icons.h) with its top-left at (x, y):
     *        set bits are drawn in `level`, clear bits leave the picture.
     *        Rows of (w + 7) / 8 bytes, leftmost pixel in the top bit.
     */
    void DrawMask(int x, int y, int w, int h, const uint8_t* bits, uint8_t level);

    /**
     * @brief A line from (x0, y0) to (x1, y1) of `width` with round ends, in
     *        pixel-edge coordinates (fractions allowed; smooth edges).
     */
    void StrokeLine(float x0, float y0, float x1, float y1, float width, uint8_t level);

    /**
     * @brief Fill any shape inside `box` with smooth edges: `inside(px, py)`
     *        (pixel-edge coordinates, floats) says whether a point is in it;
     *        each pixel is sampled 4 x 4 times. For icons (light_panel).
     */
    template <typename Inside>
    void FillCovered(const Rect& box, uint8_t level, const Inside& inside) {
        FillCoveredQuick(box, level, inside, [](int, int) { return -1; });
    }

    /**
     * @brief FillCovered() with a quick look first: `quick(x, y)` returns the
     *        pixel's coverage when it can tell without sampling (0 = none,
     *        16 = whole), -1 to sample it. It must only answer what sampling
     *        would give (the pixels stay the same).
     */
    template <typename Inside, typename Quick>
    void FillCoveredQuick(const Rect& box, uint8_t level, const Inside& inside, const Quick& quick) {
        constexpr int kSub = 4;
        for (int y = box.y; y < box.y + box.h; ++y) {
            for (int x = box.x; x < box.x + box.w; ++x) {
                int n = quick(x, y);
                if (n >= 0) {
                    Blend(x, y, level, n);
                    continue;
                }
                n = 0;
                for (int sy = 0; sy < kSub; ++sy) {
                    for (int sx = 0; sx < kSub; ++sx) {
                        if (inside(x + (2 * sx + 1) / (2.0f * kSub), y + (2 * sy + 1) / (2.0f * kSub))) ++n;
                    }
                }
                Blend(x, y, level, n);
            }
        }
    }

    /**
     * @brief Draw one line of UTF-8 text with its top-left at (x, y).
     * @return x after the last character
     */
    int DrawText(int x, int y, const char* utf8, uint8_t level, ui_font::Size size = ui_font::Size::Large,
                 ui_font::Weight weight = ui_font::Weight::Regular);

    /** @brief Draw one line of text aligned inside `r` (vertically centered). */
    void DrawTextIn(const Rect& r, const char* utf8, uint8_t level, Align align = Align::Center,
                    ui_font::Size size = ui_font::Size::Large, ui_font::Weight weight = ui_font::Weight::Regular);

    /**
     * @brief Draw text broken into lines at any character to fit `r`
     *        (file names have no spaces to break at), centered; the last
     *        line that fits ends in an ellipsis when text is left over.
     */
    void DrawTextWrapped(const Rect& r, const char* utf8, uint8_t level, ui_font::Size size = ui_font::Size::Large,
                         ui_font::Weight weight = ui_font::Weight::Regular);

    /**
     * @brief Copy a w x h image with its top-left at (x, y): row-major, two
     *        pixels per byte, left pixel in the high nibble.
     */
    void DrawPacked(int x, int y, int w, int h, const uint8_t* packed);

private:
    /** @brief Blend (x, y) toward `level` by coverage / 16 (16: set it). */
    void Blend(int x, int y, uint8_t level, int coverage);

    uint8_t* frame_;
    int native_w_;
    int native_h_;
};

/**
 * @brief `text` cut to `max_w` pixels with "…" in the middle, so that its end
 *        stays (a book title ends in its volume): half the room for the end,
 *        the rest for the start. Text that fits is returned as it is.
 */
std::string FitTextMiddle(const std::string& text, int max_w, ui_font::Size size);

} // namespace ui
