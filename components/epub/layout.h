/**
 * @file layout.h
 * @brief What the EPUB layout makes: pages of lines (or vertical columns)
 *        with each word's place, in integer pixels.
 *
 * Positions are logical so one layout serves both directions:
 * - inline axis: along a line (left -> right) or a column (top -> bottom);
 * - block axis: from line to line (top -> bottom) or column to column
 *   (right -> left).
 * page_draw maps them to the panel.
 */
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "vertical_text.h"

namespace epub {

struct LayoutParams {
    int page_width = 684;
    int page_height = 1216;
    int margin_top = 64;
    int margin_right = 48;
    int margin_bottom = 64;
    int margin_left = 48;
    int font_size = 34;              // body em, px
    int line_pitch_percent = 175;    // line advance as % of the line's em
    int ruby_percent = 50;           // ruby em as % of the base em
    bool vertical = true;            // set in columns (right to left)
    int paragraph_space_percent = 0; // extra space after each paragraph, % of the em
    // Kept free below a column for the status bar at the bottom (its tallest
    // band, main/ui/status_bar.cc: the text line 32 px and the thickest
    // progress bar 12 px; TextSettings::Params()), whatever its items: a
    // hanging 、。 stays out of it.
    int hang_reserve = 44;

    int TextWidth() const { return page_width - margin_left - margin_right; }
    int TextHeight() const { return page_height - margin_top - margin_bottom; }
    /** @brief Length of a line (horizontal) or a column (vertical). */
    int InlineLength() const { return vertical ? TextHeight() : TextWidth(); }
    /** @brief Room for lines (horizontal) or columns (vertical) on a page. */
    int BlockLength() const { return vertical ? TextWidth() : TextHeight(); }
    int RubySize(int em) const { return em * ruby_percent / 100; }
    /** @brief Room past a line's (column's) end for a hanging 、。: the margin there, less the reserve. */
    int HangRoom() const { return vertical ? margin_bottom - hang_reserve : margin_right; }
    int Pitch(int em) const { return em * line_pitch_percent / 100; }
};

// ---- A line as the paragraph makes it (each word its own string) ------------

/** @brief Emphasis marks (傍点) on a word's characters. */
enum class Emphasis : uint8_t { None, Sesame, Dot };
/** @brief A word set smaller and raised or lowered (<sup>, <sub>, vertical-align). */
enum class Script : uint8_t { Normal, Super, Sub };

/** @brief A super- or subscript's em: 60 % of the line's. */
inline int ScriptEm(int em) { return em * 60 / 100; }

struct WordOut {
    std::string text;  // an image word: the picture's path in the ZIP
    int16_t pos = 0;   // inline offset from the line's start
    int16_t size = 0;  // inline extent
    bool bold = false;
    vertical::Behavior behavior = vertical::Behavior::Upright;
    Emphasis emphasis = Emphasis::None;
    Script script = Script::Normal;
    bool image = false;       // a picture in one em box (外字 and other small images)
    uint8_t image_chars = 0;  // characters an image word counts as (0 or 1; see WordChars())
};

/** @brief Ruby over (horizontal) or to the right of (vertical) the base range [pos, pos + size). */
struct RubyOut {
    std::string text;
    int16_t pos = 0;
    int16_t size = 0;
};

struct LineOut {
    std::vector<WordOut> words;
    std::vector<RubyOut> rubies;
    int inline_start = 0;   // inline offset of the line's start from the text area's inline start
    int16_t em = 0;         // the line's em, px
    int16_t thickness = 0;  // the line box along the block axis (the pitch)
    bool heading = false;
    bool hangs = false;     // its last word hangs past its end (not kept in Line)
};

// ---- A page as it is kept (stage E2: compact) ----------------------------------
//
// A page's words and ruby are its text buffer's ranges: no allocation per
// word (a 100,000-character chapter is about 400 pages), 8 bytes a word. A
// page's text stays well under 64 KB; a word is at most a line long (longer
// ones are cut), so under 256 bytes (AddLine() cuts what is not).

struct PlacedWord {
    uint16_t text = 0;  // offset in Page::text
    uint8_t len = 0;    // bytes
    // kBold | behavior << 1 | emphasis << 3 | script << 5 | kImage. An image
    // word has no behavior (it is one upright box): those two bits hold the
    // characters it counts as instead (ImageChars()).
    uint8_t flags = 0;
    int16_t pos = 0;    // inline offset from the line's start
    int16_t size = 0;   // inline extent

    static constexpr uint8_t kBold = 1;
    static constexpr uint8_t kImage = 0x80;
    bool Bold() const { return (flags & kBold) != 0; }
    bool Image() const { return (flags & kImage) != 0; }
    vertical::Behavior Behavior() const {
        return Image() ? vertical::Behavior::Upright : static_cast<vertical::Behavior>((flags >> 1) & 3);
    }
    int ImageChars() const { return (flags >> 1) & 3; }
    epub::Emphasis Emphasis() const { return static_cast<epub::Emphasis>((flags >> 3) & 3); }
    epub::Script Script() const { return static_cast<epub::Script>((flags >> 5) & 3); }
};
static_assert(sizeof(PlacedWord) == 8, "a page keeps 8 bytes a word");

struct PlacedRuby {
    uint16_t text = 0;
    uint8_t len = 0;
    uint8_t unused = 0;
    int16_t pos = 0;
    int16_t size = 0;
};

struct Line {
    uint32_t first_word = 0;  // in Page::words
    uint32_t first_ruby = 0;  // in Page::rubies
    uint16_t word_count = 0;
    uint16_t ruby_count = 0;
    int16_t block_pos = 0;     // block-axis offset of the line box from the text area's block start
    int16_t inline_start = 0;  // inline offset of the line's start from the text area's inline start
    int16_t em = 0;            // the line's em, px
    int16_t thickness = 0;     // the line box along the block axis (the pitch)
    bool heading = false;
};

struct Page {
    std::vector<Line> lines;
    std::vector<PlacedWord> words;
    std::vector<PlacedRuby> rubies;
    std::string text;       // the words' and ruby's bytes, one after another
    std::string image;      // a full-page picture (path in the ZIP); no lines then
    int spine_index = -1;
    int page_in_chapter = 0;
    // Characters of the chapter's text before this page (word code points,
    // ruby not counted): the reading position, the same at any font size.
    int first_char = 0;

    std::string_view Text(const PlacedWord& w) const { return std::string_view(text.data() + w.text, w.len); }
    std::string_view Text(const PlacedRuby& r) const { return std::string_view(text.data() + r.text, r.len); }
    const PlacedWord* Words(const Line& l) const { return words.data() + l.first_word; }
    const PlacedRuby* Rubies(const Line& l) const { return rubies.data() + l.first_ruby; }

    /** @brief Add a line (its strings copied into the buffer) at block position `block_pos`. */
    void AddLine(const LineOut& line, int block_pos);
    /** @brief Give back the spare capacity (a finished page). */
    void Shrink();
    /** @brief Bytes this page holds (its containers' capacity), for the log. */
    size_t Bytes() const;
    /** @brief The characters word `w` counts as in Page::first_char (WordChars()). */
    int Chars(const PlacedWord& w) const;
    /** @brief The first character after this page: first_char plus its words' characters. */
    int EndChar() const;
};

/**
 * @brief Characters a word counts as in the reading position: a text word
 *        its code points; an image word `image_chars` (an image with a
 *        "gaiji" class 1, as the geta mark it was before; another small
 *        image 0, as the page of its own it was before), so the places kept
 *        from earlier versions stay the same.
 */
int WordChars(const WordOut& w);

}  // namespace epub
