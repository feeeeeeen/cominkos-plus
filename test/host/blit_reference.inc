/**
 * @file fb_blit.cc
 * @brief Portrait levels -> native landscape 4 bpp framebuffer.
 */

#include "fb_blit.h"

#include <cstddef>

namespace viewer {



bool BlitLevelsOld(const page_image::GrayImage& levels, uint8_t* fb, int native_w, int native_h,
                const uint8_t* level_codes, page_image::VerticalAlign align) {
    const int page_w = native_h; // portrait width
    const int page_h = native_w; // portrait height
    if (levels.width() > page_w || levels.height() > page_h) return false;
    const int bytes_per_row = native_w / 2;
    const int origin_x = (page_w - levels.width()) / 2;
    const int spare = page_h - levels.height();
    const int origin_y = align == page_image::VerticalAlign::Top      ? 0
                         : align == page_image::VerticalAlign::Bottom ? spare
                                                                      : spare / 2;

    // Identity, or the caller's codes (values above 15 never reach here).
    uint8_t codes[16];
    for (int v = 0; v < 16; ++v) codes[v] = static_cast<uint8_t>(v);
    if (level_codes != nullptr) {
        for (int v = 0; v < 8; ++v) codes[v] = level_codes[v] & 0x0F;
    }

    for (int y = 0; y < levels.height(); ++y) {
        const int nx = origin_y + y; // native x: one native column per portrait row
        const uint8_t* src = levels.row(y);
        const bool high = (nx & 1) != 0;
        uint8_t* byte = fb + static_cast<size_t>(page_w - 1 - origin_x) * bytes_per_row + (nx >> 1);
        // Portrait x grows -> native y falls by one row.
        if (high) {
            for (int x = 0; x < levels.width(); ++x, byte -= bytes_per_row) {
                *byte = static_cast<uint8_t>((*byte & 0x0F) | (codes[src[x] & 0x0F] << 4));
            }
        } else {
            for (int x = 0; x < levels.width(); ++x, byte -= bytes_per_row) {
                *byte = static_cast<uint8_t>((*byte & 0xF0) | codes[src[x] & 0x0F]);
            }
        }
    }
    return true;
}

} // namespace viewer
