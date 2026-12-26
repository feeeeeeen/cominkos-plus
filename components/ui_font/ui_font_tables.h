/**
 * @file ui_font_tables.h
 * @brief Layout of the generated glyph tables (gen_ui_font.py writes
 *        ui_font_large.cc, ui_font_largeBold.cc and ui_font_small.cc into
 *        the build directory).
 *
 * Each glyph is cropped to its ink: `width` x `height` pixels, 2 bits per
 * pixel (coverage 0..3), 4 pixels per byte with the leftmost in the top two
 * bits, rows padded to whole bytes. It is placed `left` pixels right of the
 * pen and `top` pixels below the top of the line (negative: above it). A
 * glyph may be wider than the cell, and may reach a few pixels above or
 * below the line (accented capitals, descenders of rare characters).
 */

#pragma once

#include <cstdint>

namespace ui_font_data {

struct Font {
    int cell;          ///< line height in pixels
    int baseline;      ///< baseline, in pixels from the top of the line
    int count;         ///< number of glyphs
    const uint16_t* codepoints;  ///< sorted, `count` entries
    const uint32_t* offsets;     ///< byte offset of each glyph in `glyphs`
    const uint8_t* advances;     ///< advance in pixels
    const int8_t* left;          ///< ink left of the pen (may be negative)
    const int8_t* top;           ///< ink top from the top of the line
    const uint8_t* width;        ///< ink width in pixels (0: nothing to draw)
    const uint8_t* height;       ///< ink height in pixels
    const uint8_t* glyphs;       ///< packed glyph rows
};

/** @brief The characters of the fixed UI text (collected from the sources). */
extern const Font kLarge;
/** @brief The same characters in bold. */
extern const Font kLargeBold;
/** @brief The full set (JIS X 0208 Level 1 and 2), for text from the SD card. */
extern const Font kSmall;

} // namespace ui_font_data
