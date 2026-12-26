/**
 * @file fb_blit.h
 * @brief Quantized portrait image -> native landscape 4 bpp framebuffer.
 *
 * Kept free of EPDiy so the host test (test/host) can check it.
 */

#pragma once

#include <cstdint>

#include "PageImage.h"

namespace viewer {

/**
 * @brief Panel codes for 8 even gray steps under the vendor 8-gray GL
 *        waveform (my_gray8_gl16.h). That waveform drives the 16 codes as 8
 *        groups: {0} {1,2} {3,4,5} {6,7,8} {9,10,11} {12,13} {14} {15}
 *        (found by comparing its drive sequences); this picks one code per
 *        group, the lighter of a pair and the middle of a triple.
 */
extern const uint8_t kGray8Codes[8];

/**
 * @brief Write `levels` (pixels 0..15, 0 = black) on a portrait page: centered
 *        across, and centered / at the top / at the bottom (`align`; ComInkOS
 *        "画像の位置").
 *
 * The panel is native landscape, native_w x native_h (1216 x 684); the page
 * is portrait, native_h x native_w (684 x 1216). Portrait (x, y) maps to
 * native (y, native_h - 1 - x), as epd_logical_to_physical(). Two pixels per
 * byte, EPDiy order: even native x in the low nibble, odd in the high one.
 * Pixels outside the image are not touched (clear the buffer first).
 * With `level_codes`, pixel value v is written as level_codes[v] (e.g.
 * kGray8Codes for an 8-level image).
 *
 * @return False when the image is larger than the page.
 */
bool BlitLevels(const page_image::GrayImage& levels, uint8_t* fb, int native_w, int native_h,
                const uint8_t* level_codes = nullptr,
                page_image::VerticalAlign align = page_image::VerticalAlign::Center);

/**
 * @brief The whole frame in one pass: white around the image, and each
 *        pixel value v written as level value_levels[v] (the plain quantize
 *        table, page_image::buildLevelLut(); nullptr = already levels), then
 *        through `level_codes` as BlitLevels().
 *
 * Gives exactly memset(fb, 0xFF) + quantize (no dither) + BlitLevels().
 */
bool ComposePage(const page_image::GrayImage& image, const uint8_t* value_levels, uint8_t* fb, int native_w,
                 int native_h, const uint8_t* level_codes = nullptr,
                 page_image::VerticalAlign align = page_image::VerticalAlign::Center);

/**
 * @brief Which way a 横表示 page is turned (docs/page-pipeline-ja.md
 *        10.). False: the device is held with the portrait bottom edge on the
 *        right, so the viewer's up is the native y = 0 edge and the picture
 *        goes in as it is: native (x, y) = picture (x, y). True: held the
 *        other way, native (x, y) = picture (native_w - 1 - x,
 *        native_h - 1 - y). The one place to change it.
 */
constexpr bool kLandscapeFlipped = false;

/**
 * @brief ComposePage() for a page shown sideways (横表示): `image` (at most
 *        native_w x native_h) centered both ways on the native frame, not
 *        turned (or turned half round with `flipped`), white around it.
 *        `value_levels` and `level_codes` as ComposePage().
 *
 * @return False when the image is larger than the frame.
 */
bool ComposeLandscape(const page_image::GrayImage& image, const uint8_t* value_levels, uint8_t* fb, int native_w,
                      int native_h, const uint8_t* level_codes = nullptr, bool flipped = kLandscapeFlipped);

} // namespace viewer
