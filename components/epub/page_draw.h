/**
 * @file page_draw.h
 * @brief Draws a laid-out page (layout.h) on the 16-level frame.
 *
 * Horizontal lines go top to bottom; the glyphs sit on a baseline with the
 * leading split above and below the line's ascent + descent. Vertical
 * columns go right to left; each column's em is centred in its pitch, each
 * upright character in an em box (its baseline EmBoxTop() below the box
 * top). Ruby sits in the leading: above a line, right of a column.
 *
 * Vertical forms (docs/epub-ja.md): the font's 'vert' substitute
 * when VertPolicy allows it; otherwise brackets, dashes and long marks are
 * turned 90 degrees clockwise in their em, 、。 move to the upper right and
 * small kana move up and right (crosspoint-jp's measured offsets).
 * Sideways runs are turned clockwise, centred on the column; tate-chu-yoko
 * is set horizontally in one em (a smaller size when it is wider).
 * A character the font lacks is drawn as a thin box (tofu).
 *
 * Emphasis marks (傍点) sit where ruby does, one per character (not on
 * punctuation, brackets or spaces, nor where ruby is drawn): a filled circle
 * or a sesame drop, drawn here (not a glyph), about a third of the em.
 * Super- and subscripts are set at 60 % of the em: in a column to its right
 * (left), on a line to its top (bottom). A small picture fills an em box.
 *
 * All arithmetic is integer.
 */
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "frame.h"
#include "layout.h"
#include "text_font.h"

namespace epub {

enum class VertPolicy : uint8_t {
    All,          // every glyph the font's 'vert' maps
    Punctuation,  // only vertical::ShouldUseVertGlyph() characters (crosspoint-jp's choice)
    None,         // never: the fallback tables only (to compare)
};

struct DrawOptions {
    VertPolicy vert = VertPolicy::All;
    bool ruby = true;
    bool tofu = true;  // a box for a missing character
    /** @brief Glyph ink 0..255 through this table first (文字の濃さ); nullptr: as it is. */
    const uint8_t* coverage = nullptr;
    /**
     * @brief Called around each line and picture drawn (both or neither):
     *        on the device, the PSRAM gate (main/app/psram_gate.h) keeps
     *        this streaming of the frame out of a panel update.
     */
    void (*heavy_begin)() = nullptr;
    void (*heavy_end)() = nullptr;
    /** @brief Draws picture `path` (in the ZIP) fitted into the box; nullptr: a gray box. */
    std::function<void(const std::string& path, Frame& frame, int x, int y, int w, int h)> image;
    /**
     * @brief A small picture in the text (外字 and the like, one em box):
     *        picture `path` fitted and centred in a `size` x `size` box, as
     *        ink (0 paper .. 255 black, `size` * `size` bytes, row by row).
     *        Called once a page for each picture and size (before the lines
     *        are drawn, outside heavy_begin / heavy_end). False or nullptr:
     *        the geta mark (〓) in its place.
     */
    std::function<bool(const std::string& path, int size, std::vector<uint8_t>* ink)> small_image;
};

struct DrawStats {
    int glyphs = 0;
    int vert_substituted = 0;
    int fallback_rotated = 0;
    int fallback_shifted = 0;
    int small_kana_shifted = 0;
    int missing = 0;
    int emphasis_marks = 0;   // 傍点 drawn
    int script_words = 0;     // super- and subscript words drawn
    int inline_images = 0;    // small pictures drawn (the geta mark for one not decoded)
    int images_decoded = 0;   // small_image calls (once per picture and size a page)
};

void DrawPage(const Page& page, const LayoutParams& params, FontProvider& fonts, Frame& frame,
              const DrawOptions& options, DrawStats* stats = nullptr);

}  // namespace epub
