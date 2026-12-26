/**
 * @file ui_font.h
 * @brief Built-in UI font (LINE Seed JP, BIZ UDGothic for the characters it
 *        lacks) in two sizes, the large one also in bold. 2-bit coverage,
 *        glyphs cropped to their ink, an advance per glyph.
 *
 * Large holds only the characters of the fixed UI text (collected from the
 * firmware's string literals at build time); Small holds the full set
 * (JIS X 0208 Level 1 and 2) for text from the SD card. A character Large
 * lacks is drawn with Small's glyph, on the same baseline. Bold exists for
 * Large only; Small is always regular.
 */

#pragma once

#include <cstdint>

namespace ui_font {

enum class Size : uint8_t { Large, Small };
enum class Weight : uint8_t { Regular, Bold };

/** @brief Line height in pixels. */
int Cell(Size size);

/** @brief Line height in pixels. */
inline int LineHeight(Size size) { return Cell(size); }

/** @brief One glyph to draw, from Lookup(). */
struct Glyph {
    const uint8_t* bits = nullptr; ///< nullptr: nothing to draw
    int left = 0;                  ///< ink left of the pen
    int top = 0;                   ///< ink top from the top of the line
    int width = 0;
    int height = 0;
    int advance = 0;

    /** @brief Coverage at (x, y) inside the ink box: 0 (none) .. 3 (full). */
    uint8_t Coverage(int x, int y) const {
        const uint8_t byte = bits[y * ((width + 3) >> 2) + (x >> 2)];
        return static_cast<uint8_t>((byte >> (6 - 2 * (x & 3))) & 0x3);
    }
};

/**
 * @brief The glyph of `cp`. Large (regular or bold) falls back to Small's
 *        glyph (logged once per character); a character in neither draws
 *        nothing and advances half a line (ASCII and Latin-1) or a line.
 */
Glyph Lookup(uint32_t cp, Size size, Weight weight = Weight::Regular);

/** @brief Horizontal advance of `cp` in pixels. */
int Advance(uint32_t cp, Size size, Weight weight = Weight::Regular);

/** @brief Whether that font itself has a glyph for `cp` (no fallback). */
bool HasGlyph(uint32_t cp, Size size, Weight weight = Weight::Regular);

/** @brief How many characters were drawn in the large size from the small font
 *  (the build did not collect them; each one counted once). For the checks. */
int LargeFallbackCount();

/**
 * @brief Decode one UTF-8 character.
 * @return Pointer past it, or nullptr at the end of the string
 */
const char* NextCodepoint(const char* s, uint32_t* cp);

/** @brief Width of a single-line UTF-8 string in pixels (sum of advances). */
int TextWidth(const char* utf8, Size size, Weight weight = Weight::Regular);

} // namespace ui_font
