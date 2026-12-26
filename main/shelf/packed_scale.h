/**
 * @file packed_scale.h
 * @brief 16-level packed pictures (two pixels a byte, left high) shrunk and
 *        enlarged, integers only: the home screen's covers, the EPUB
 *        bookshelf's small covers.
 */
#pragma once

#include <cstdint>

namespace shelf {

/**
 * @brief A 16-level packed picture shrunk by the area average (two pixels a
 *        byte, left high). Integers only (F1): the overlap of
 *        source and destination pixels in units of 1/(dw * dh), the
 *        horizontal pass then the vertical one, rounded to the nearest level.
 *        `sw` even.
 */
void ShrinkPacked(const uint8_t* src, int sw, int sh, uint8_t* dst, int dw, int dh);
/** @brief A 16-level packed picture enlarged (bilinear, 8-bit fixed point: F4). */
void StretchPacked(const uint8_t* src, int sw, int sh, uint8_t* dst, int dw, int dh);

} // namespace shelf
