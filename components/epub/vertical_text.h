/*
 * How characters behave in vertical text (tategaki).
 *
 * IsUprightInVertical(), IsSmallKana(), the small kana offsets and
 * ShouldUseVertGlyph() are adapted from crosspoint-jp
 * (lib/GfxRenderer/VerticalTextUtils.h, e38baec; MIT, Copyright (c) 2025
 * Dave Allie, Copyright (c) 2025 aBER, Japanese additions by zrn-ns;
 * LICENSE-crosspoint-jp). The fallback tables (FallbackRotates(),
 * FallbackShiftsToUpperRight()) are new: they stand in for a font without
 * a 'vert' substitute (crosspoint-jp leaves such a glyph upright).
 */
#pragma once

#include <cstdint>

namespace epub {
namespace vertical {

/** @brief How a word is set in a vertical column. */
enum class Behavior : uint8_t {
    Upright,      // CJK, kana: drawn upright, one em down
    Sideways,     // Latin, 3+ digits: the run turned 90 degrees clockwise
    TateChuYoko,  // 1-2 digits (or CSS text-combine-upright): horizontal in one em
};

/** @brief CJK ideographs, kana, CJK symbols, full-width forms: upright in vertical text. */
inline constexpr bool IsUprightInVertical(uint32_t cp) {
    return (cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3400 && cp <= 0x4DBF) ||
           (cp >= 0x3040 && cp <= 0x309F) || (cp >= 0x30A0 && cp <= 0x30FF) ||
           (cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFF00 && cp <= 0xFFEF) ||
           (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x3200 && cp <= 0x32FF) ||
           (cp >= 0x3300 && cp <= 0x33FF) || (cp >= 0x3100 && cp <= 0x312F) ||
           (cp >= 0xAC00 && cp <= 0xD7AF) || (cp >= 0x31F0 && cp <= 0x31FF) ||
           (cp >= 0x20000 && cp <= 0x3FFFF) ||
           // General punctuation that Japanese text sets in its own em
           // (not in crosspoint-jp, where they joined Latin runs).
           cp == 0x2014 || cp == 0x2015 || cp == 0x2025 || cp == 0x2026 || cp == 0x203B ||
           cp == 0x2018 || cp == 0x2019 || cp == 0x201C || cp == 0x201D || cp == 0x22EF ||
           (cp >= 0x2460 && cp <= 0x24FF) || (cp >= 0x25A0 && cp <= 0x25FF) || (cp >= 0x2600 && cp <= 0x26FF);
}

/*
 * Small kana in vertical text sit toward the upper right (JLREQ 3.1.4).
 * crosspoint-jp measured the shift of the 'vert' forms against the base
 * glyphs in seven typefaces: about 0.108 em right and 0.103 em up. Used
 * only when the font has no 'vert' substitute for the character.
 */
static constexpr int kSmallKanaDxPercent = 11;  // rightward, % of em
static constexpr int kSmallKanaDyPercent = 10;  // upward, % of em

inline constexpr bool IsSmallKana(uint32_t cp) {
    switch (cp) {
        case 0x3041: case 0x3043: case 0x3045: case 0x3047: case 0x3049:  // ぁぃぅぇぉ
        case 0x3063: case 0x3083: case 0x3085: case 0x3087: case 0x308E:  // っゃゅょゎ
        case 0x3095: case 0x3096:                                          // ゕゖ
        case 0x30A1: case 0x30A3: case 0x30A5: case 0x30A7: case 0x30A9:  // ァィゥェォ
        case 0x30C3: case 0x30E3: case 0x30E5: case 0x30E7: case 0x30EE:  // ッャュョヮ
        case 0x30F5: case 0x30F6:                                          // ヵヶ
            return true;
        default:
            return cp >= 0x31F0 && cp <= 0x31FF;  // small katakana for Ainu
    }
}

/**
 * @brief Punctuation, brackets and long marks whose vertical form differs.
 *        crosspoint-jp substitutes only these; here the 'vert' table of the
 *        font decides (VertPolicy in page_draw.h), and this list is what
 *        "punctuation only" means.
 */
inline constexpr bool ShouldUseVertGlyph(uint32_t cp) {
    if (cp == 0x3001 || cp == 0x3002) return true;  // 、。
    if (cp >= 0x3008 && cp <= 0x3011) return true;  // 〈〉《》「」『』【】
    if (cp >= 0x3014 && cp <= 0x301B) return true;  // 〔〕〖〗〘〙〚〛
    if (cp >= 0x301C && cp <= 0x301F) return true;  // 〜〝〞〟
    if (cp == 0xFF01 || cp == 0xFF1F) return true;  // ！？
    if (cp == 0xFF08 || cp == 0xFF09) return true;  // （）
    if (cp == 0xFF0C || cp == 0xFF0E) return true;  // ，．
    if (cp == 0xFF1A || cp == 0xFF1B) return true;  // ：；
    if (cp == 0xFF3B || cp == 0xFF3D) return true;  // ［］
    if (cp == 0xFF5B || cp == 0xFF5D) return true;  // ｛｝
    if (cp == 0xFF5E || cp == 0xFF0D || cp == 0xFF1D) return true;  // ～－＝
    if (cp == 0x30FC) return true;                  // ー
    if (cp == 0x2014 || cp == 0x2015) return true;  // —―
    if (cp == 0x2025 || cp == 0x2026) return true;  // ‥…
    if (cp == 0x22EF) return true;                  // ⋯
    if (cp >= 0x2018 && cp <= 0x201D) return true;  // ‘’“”
    return false;
}

/** @brief Without a 'vert' form: turn the horizontal glyph 90 degrees clockwise in its em. */
inline constexpr bool FallbackRotates(uint32_t cp) {
    switch (cp) {
        case 0x3008: case 0x3009: case 0x300A: case 0x300B: case 0x300C: case 0x300D:
        case 0x300E: case 0x300F: case 0x3010: case 0x3011: case 0x3014: case 0x3015:
        case 0x3016: case 0x3017: case 0x3018: case 0x3019: case 0x301A: case 0x301B:
        case 0x301C: case 0x301D: case 0x301E: case 0x301F:
        case 0xFF08: case 0xFF09: case 0xFF3B: case 0xFF3D: case 0xFF5B: case 0xFF5D:
        case 0xFF5E: case 0xFF0D: case 0xFF1D: case 0xFF1A: case 0xFF1B:
        case 0x30FC: case 0x2014: case 0x2015: case 0x2025: case 0x2026: case 0x22EF:
        case 0x2018: case 0x2019: case 0x201C: case 0x201D:
            return true;
        default:
            return false;
    }
}

/** @brief Without a 'vert' form: move the glyph from the lower left to the upper right of its em. */
inline constexpr bool FallbackShiftsToUpperRight(uint32_t cp) {
    return cp == 0x3001 || cp == 0x3002 || cp == 0xFF0C || cp == 0xFF0E;
}

/** @brief Share of the em the fallback shift moves 、。 by (right and up). */
static constexpr int kPunctShiftPercent = 50;

}  // namespace vertical
}  // namespace epub
