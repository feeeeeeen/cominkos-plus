/**
 * @file text_font.h
 * @brief What the EPUB layout and the page drawing need from a font.
 *
 * The layout measures with these and the drawing asks for the glyph
 * pictures; components/text_font implements them with FreeType (a TTF/OTF
 * on the SD card). All sizes are integers: pixels, or 26.6 fixed point
 * (1/64 px) for advances and kerning, summed and rounded once per word.
 *
 * Glyph ids are the implementation's own (it may put a fallback face's
 * glyphs in another range); 0 is "the font has no such character".
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace epub {

/** @brief A glyph's 8-bit coverage (0 = paper, 255 = ink), placed against the pen. */
struct GlyphImage {
    int left = 0;    // pen x -> first column
    int top = 0;     // rows above the baseline (FreeType's bitmap_top)
    int width = 0;
    int height = 0;
    int pitch = 0;   // bytes per row
    const uint8_t* coverage = nullptr;  // valid until the next call into the font
};

/** @brief One face at one pixel size. */
class TextFont {
public:
    virtual ~TextFont() = default;

    /** @brief The em, in pixels (the size asked for). */
    virtual int Em() const = 0;
    /** @brief Pixels above the baseline that the line box takes (> 0). */
    virtual int Ascender() const = 0;
    /** @brief Pixels below the baseline that the line box takes (> 0). */
    virtual int Descender() const = 0;
    /**
     * @brief Pixels from the top of the ideographic em box to the baseline.
     *        Vertical text puts each upright glyph in an em box; its baseline
     *        is this far below the box top.
     */
    virtual int EmBoxTop() const = 0;

    virtual uint32_t GlyphIndex(uint32_t codepoint) = 0;
    /** @brief Horizontal advance in 26.6. */
    virtual int32_t Advance(uint32_t glyph) = 0;
    /** @brief Kerning between two glyphs in 26.6 (0 without a kern table). */
    virtual int32_t Kerning(uint32_t left, uint32_t right) = 0;
    /** @brief The 'vert' substitute of `glyph`, or `glyph` when it has none. */
    virtual uint32_t VerticalGlyph(uint32_t glyph) = 0;
    /** @brief Render (or take from the cache) `glyph`; false when it cannot. */
    virtual bool Glyph(uint32_t glyph, GlyphImage* out) = 0;
};

/** @brief Gives the faces at the sizes the layout asks for (kept alive by the provider). */
class FontProvider {
public:
    virtual ~FontProvider() = default;
    /** @return nullptr when no face can be made (no font, or no bold face: the regular one is used then) */
    virtual TextFont* Get(int pixelSize, bool bold) = 0;
};

/** @brief Advance of a UTF-8 string with kerning, in whole pixels (rounded once). */
int TextAdvance(TextFont& font, std::string_view utf8);
/** @brief Same as TextAdvance(), in 26.6. */
int32_t TextAdvance26_6(TextFont& font, const char* utf8, size_t bytes);

}  // namespace epub
